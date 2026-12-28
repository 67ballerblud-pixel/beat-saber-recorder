#include "stream.hpp"
#include "logging.hpp"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {
const char* kBoundary = "povframe";
const int kMaxClients = 4;

const char* kPage =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>POV Recorder live view</title>"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<style>html,body{margin:0;height:100%;background:#000;overflow:hidden}"
    "img{width:100vw;height:100vh;object-fit:contain;display:block}"
    "#s{position:fixed;left:12px;top:10px;color:#888;font:14px sans-serif}</style></head><body>"
    "<img id=\"v\" alt=\"\"><div id=\"s\">connecting...</div>"
    "<script>var v=document.getElementById('v'),s=document.getElementById('s');"
    "function go(){v.src='/stream?'+Date.now();}"
    "v.onload=function(){s.style.display='none'};"
    "v.onerror=function(){s.style.display='block';s.textContent='waiting for the game...';setTimeout(go,1000)};"
    "document.ondblclick=function(){if(document.fullscreenElement)document.exitFullscreen();"
    "else document.documentElement.requestFullscreen()};go();</script></body></html>";

std::mutex g_m;
std::condition_variable g_cv;
std::shared_ptr<const std::vector<uint8_t>> g_frame;
uint64_t g_seq = 0;
std::atomic<bool> g_running{false};
std::atomic<int> g_clients{0};
std::atomic<int> g_port{0};
int g_listenFd = -1;
std::thread g_acceptThread;

bool SendAll(int fd, const void* data, size_t n) {
    const char* p = static_cast<const char*>(data);
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);  // never raise SIGPIPE: it would kill the game
        if (w <= 0) return false;
        p += w;
        n -= (size_t)w;
    }
    return true;
}

bool SendStr(int fd, const std::string& s) { return SendAll(fd, s.data(), s.size()); }

void ServeClient(int fd) {
    struct Guard {
        int fd;
        ~Guard() {
            close(fd);
            g_clients--;
        }
    } guard{fd};

    timeval tv{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);

    char req[2048];
    ssize_t n = recv(fd, req, sizeof req - 1, 0);
    if (n <= 0) return;
    req[n] = 0;
    std::string line(req, strcspn(req, "\r\n"));
    std::string path = "/";
    auto sp1 = line.find(' ');
    if (line.compare(0, 4, "GET ") == 0 && sp1 != std::string::npos) {
        auto sp2 = line.find(' ', sp1 + 1);
        path = line.substr(sp1 + 1, sp2 == std::string::npos ? std::string::npos : sp2 - sp1 - 1);
    } else {
        SendStr(fd, "HTTP/1.1 405 Method Not Allowed\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
        return;
    }

    if (path.rfind("/stream", 0) == 0) {
        if (!SendStr(fd, std::string("HTTP/1.1 200 OK\r\nCache-Control: no-cache, no-store\r\nPragma: no-cache\r\n"
                                     "Connection: close\r\nContent-Type: multipart/x-mixed-replace; boundary=") +
                             kBoundary + "\r\n\r\n"))
            return;
        uint64_t last = 0;
        while (g_running) {
            std::shared_ptr<const std::vector<uint8_t>> f;
            {
                std::unique_lock<std::mutex> lk(g_m);
                g_cv.wait_for(lk, std::chrono::seconds(2), [&] { return g_seq != last || !g_running; });
                if (!g_running) return;
                if (g_seq == last) continue;  // nothing new (between songs)
                last = g_seq;
                f = g_frame;
            }
            if (!f) continue;
            std::string head = std::string("--") + kBoundary + "\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                               std::to_string(f->size()) + "\r\n\r\n";
            if (!SendStr(fd, head) || !SendAll(fd, f->data(), f->size()) || !SendStr(fd, "\r\n")) return;
        }
        return;
    }

    if (path.rfind("/snapshot", 0) == 0) {
        std::shared_ptr<const std::vector<uint8_t>> f;
        {
            std::lock_guard<std::mutex> lk(g_m);
            f = g_frame;
        }
        if (!f) {
            SendStr(fd, "HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
            return;
        }
        SendStr(fd, "HTTP/1.1 200 OK\r\nConnection: close\r\nCache-Control: no-store\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                        std::to_string(f->size()) + "\r\n\r\n");
        SendAll(fd, f->data(), f->size());
        return;
    }

    if (path == "/" || path.rfind("/index", 0) == 0 || path.rfind("/?", 0) == 0) {
        std::string body = kPage;
        SendStr(fd, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\n\r\n" + body);
        return;
    }
    SendStr(fd, "HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
}

void AcceptLoop(int lfd) {
    while (g_running) {
        pollfd p{lfd, POLLIN, 0};
        int r = poll(&p, 1, 500);
        if (r <= 0) continue;
        int fd = accept(lfd, nullptr, nullptr);
        if (fd < 0) continue;
        if (g_clients >= kMaxClients) {
            const char* busy = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
            send(fd, busy, strlen(busy), MSG_NOSIGNAL);
            close(fd);
            continue;
        }
        g_clients++;
        std::thread(ServeClient, fd).detach();
    }
}
}  // namespace

namespace Stream {
bool Start(int port) {
    if (g_running) return true;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { Logger.error("live view: could not create socket"); return false; }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)port);
    if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(fd, 8) != 0) {
        Logger.error("live view: could not listen on port {} (already in use?)", port);
        close(fd);
        return false;
    }
    g_listenFd = fd;
    g_port = port;
    g_running = true;
    g_acceptThread = std::thread(AcceptLoop, fd);
    Logger.info("live view listening on port {}", port);
    return true;
}

void Stop() {
    if (!g_running.exchange(false)) return;
    g_cv.notify_all();
    if (g_acceptThread.joinable()) g_acceptThread.join();
    if (g_listenFd >= 0) { close(g_listenFd); g_listenFd = -1; }
    Logger.info("live view stopped");
}

bool Running() { return g_running; }
bool HasClients() { return g_running && g_clients > 0; }

void PushJpeg(const uint8_t* data, size_t size) {
    if (!g_running || !data || size == 0) return;
    auto f = std::make_shared<const std::vector<uint8_t>>(data, data + size);
    {
        std::lock_guard<std::mutex> lk(g_m);
        g_frame = std::move(f);
        g_seq++;
    }
    g_cv.notify_all();
}

std::string Url() {
    std::string best;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return "";
    for (ifaddrs* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        if ((i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
        char buf[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr, buf, sizeof buf);
        std::string ip = buf;
        if (std::strncmp(i->ifa_name, "wlan", 4) == 0) { best = ip; break; }  // Wi-Fi wins
        if (best.empty()) best = ip;
    }
    freeifaddrs(list);
    if (best.empty()) return "";
    return "http://" + best + ":" + std::to_string(g_port.load() ? g_port.load() : 8080) + "/";
}
}  // namespace Stream
