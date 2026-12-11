#include "recorder.hpp"
#include "logging.hpp"

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace {
struct Frame {
    std::vector<uint8_t> rgba;
    int64_t ptsUs = 0;
};

// RGBA (bottom-up) -> NV12 (top-down), BT.709 limited range, 2x2 averaged chroma. w and h even.
void RgbaToNv12(const uint8_t* src, int w, int h, uint8_t* dst, int stride, int sliceH) {
    uint8_t* yPlane = dst;
    uint8_t* uvPlane = dst + (size_t)stride * sliceH;
    for (int y = 0; y < h; y += 2) {
        const uint8_t* r0 = src + (size_t)(h - 1 - y) * w * 4;
        const uint8_t* r1 = src + (size_t)(h - 2 - y) * w * 4;
        uint8_t* y0 = yPlane + (size_t)y * stride;
        uint8_t* y1 = y0 + stride;
        uint8_t* uv = uvPlane + (size_t)(y / 2) * stride;
        for (int x = 0; x < w; x += 2) {
            const uint8_t* p[4] = {r0 + x * 4, r0 + x * 4 + 4, r1 + x * 4, r1 + x * 4 + 4};
            uint8_t* yo[4] = {y0 + x, y0 + x + 1, y1 + x, y1 + x + 1};
            int rs = 0, gs = 0, bs = 0;
            for (int k = 0; k < 4; k++) {
                int r = p[k][0], g = p[k][1], b = p[k][2];
                *yo[k] = (uint8_t)(((47 * r + 157 * g + 16 * b + 128) >> 8) + 16);
                rs += r; gs += g; bs += b;
            }
            int r = rs >> 2, g = gs >> 2, b = bs >> 2;
            int u = ((-26 * r - 87 * g + 112 * b + 128) >> 8) + 128;
            int v = ((112 * r - 102 * g - 10 * b + 128) >> 8) + 128;
            uv[x] = (uint8_t)std::clamp(u, 0, 255);
            uv[x + 1] = (uint8_t)std::clamp(v, 0, 255);
        }
    }
}
}  // namespace

struct Recorder::Impl {
    AMediaCodec* codec = nullptr;
    AMediaMuxer* muxer = nullptr;
    int fd = -1;
    ssize_t track = -1;
    bool muxerStarted = false;
    bool finished = false;
    int w = 0, h = 0, stride = 0, sliceH = 0;

    std::mutex m;
    std::condition_variable cv;
    std::deque<Frame> q;
    std::vector<std::vector<uint8_t>> pool;
    bool stopping = false;
    std::thread worker;

    std::atomic<int> pushed{0}, dropped{0}, encoded{0}, written{0};
    bool warnedSize = false;

    void Feed(Frame& f) {
        ssize_t idx = AMediaCodec_dequeueInputBuffer(codec, 20000);
        if (idx < 0) { dropped++; return; }
        size_t cap = 0;
        uint8_t* buf = AMediaCodec_getInputBuffer(codec, (size_t)idx, &cap);
        // NV12 layout: Y plane is stride*sliceH bytes, then the UV plane. Some encoders (the Quest's
        // Qualcomm one) size the buffer for only h/2 UV rows, not sliceH/2, so only require what we write.
        size_t uvOffset = (size_t)stride * sliceH;
        size_t need = uvOffset + (size_t)(h / 2 - 1) * stride + (size_t)w;  // last byte we touch
        size_t sendSize = std::min(cap, uvOffset * 3 / 2);
        if (!buf || cap < need) {
            if (!warnedSize) {
                Logger.error("encoder input buffer too small: have {}, need {} (stride {} slice {})", cap, need, stride, sliceH);
                warnedSize = true;
            }
            AMediaCodec_queueInputBuffer(codec, (size_t)idx, 0, 0, f.ptsUs, 0);
            dropped++;
            return;
        }
        RgbaToNv12(f.rgba.data(), w, h, buf, stride, sliceH);
        AMediaCodec_queueInputBuffer(codec, (size_t)idx, 0, sendSize, f.ptsUs, 0);
        encoded++;
    }

    // Returns true once the end-of-stream marker came out of the encoder.
    bool Drain(int64_t timeoutUs) {
        AMediaCodecBufferInfo info;
        for (;;) {
            ssize_t idx = AMediaCodec_dequeueOutputBuffer(codec, &info, timeoutUs);
            if (idx == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return false;
            if (idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat* of = AMediaCodec_getOutputFormat(codec);
                track = AMediaMuxer_addTrack(muxer, of);
                AMediaFormat_delete(of);
                if (track >= 0 && AMediaMuxer_start(muxer) == AMEDIA_OK) muxerStarted = true;
                else Logger.error("muxer failed to start");
                continue;
            }
            if (idx < 0) continue;  // output buffers changed etc.
            bool eos = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
            bool config = (info.flags & 2) != 0;
            if (info.size > 0 && muxerStarted && !config) {
                size_t sz = 0;
                uint8_t* out = AMediaCodec_getOutputBuffer(codec, (size_t)idx, &sz);
                if (out) {
                    AMediaMuxer_writeSampleData(muxer, (size_t)track, out, &info);
                    written++;
                }
            }
            AMediaCodec_releaseOutputBuffer(codec, (size_t)idx, false);
            if (eos) return true;
        }
    }

    void Run() {
        for (;;) {
            Frame f;
            bool have = false, finish = false;
            {
                std::unique_lock<std::mutex> lk(m);
                cv.wait_for(lk, std::chrono::milliseconds(5), [&] { return !q.empty() || stopping; });
                if (!q.empty()) {
                    f = std::move(q.front());
                    q.pop_front();
                    have = true;
                } else if (stopping) {
                    finish = true;
                }
            }
            if (have) {
                Feed(f);
                std::lock_guard<std::mutex> lk(m);
                if (pool.size() < 6) pool.push_back(std::move(f.rgba));
            }
            Drain(0);
            if (finish) {
                ssize_t idx = -1;
                for (int i = 0; i < 50 && idx < 0; i++) {
                    idx = AMediaCodec_dequeueInputBuffer(codec, 20000);
                    if (idx < 0) Drain(0);
                }
                if (idx >= 0) AMediaCodec_queueInputBuffer(codec, (size_t)idx, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                for (int i = 0; i < 300; i++)  // up to ~3 s for the encoder to flush
                    if (Drain(10000)) break;
                return;
            }
        }
    }
};

Recorder::Recorder() : d(new Impl) {}

std::shared_ptr<Recorder> Recorder::Create(const std::string& path, int w, int h, int fps) {
    std::shared_ptr<Recorder> r(new Recorder());
    Impl& d = *r->d;
    d.w = w;
    d.h = h;

    d.fd = open(path.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0644);
    if (d.fd < 0) { Logger.error("cannot open {} for writing", path); return nullptr; }

    d.codec = AMediaCodec_createEncoderByType("video/avc");
    if (!d.codec) { Logger.error("no H.264 encoder available"); return nullptr; }

    AMediaFormat* fmt = AMediaFormat_new();
    AMediaFormat_setString(fmt, "mime", "video/avc");
    AMediaFormat_setInt32(fmt, "width", w);
    AMediaFormat_setInt32(fmt, "height", h);
    AMediaFormat_setInt32(fmt, "color-format", 21);  // COLOR_FormatYUV420SemiPlanar (NV12)
    int bitrate = (int)std::clamp((double)w * h * fps * 0.09, 4e6, 40e6);
    AMediaFormat_setInt32(fmt, "bitrate", bitrate);
    AMediaFormat_setInt32(fmt, "frame-rate", fps);
    AMediaFormat_setInt32(fmt, "i-frame-interval", 1);
    AMediaFormat_setInt32(fmt, "color-standard", 1);  // BT.709
    AMediaFormat_setInt32(fmt, "color-range", 2);     // limited
    media_status_t st = AMediaCodec_configure(d.codec, fmt, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaFormat_delete(fmt);
    if (st != AMEDIA_OK) { Logger.error("encoder configure failed: {}", (int)st); return nullptr; }
    if (AMediaCodec_start(d.codec) != AMEDIA_OK) { Logger.error("encoder start failed"); return nullptr; }

    // Ask the encoder what buffer layout it wants (API 28+, so looked up at runtime).
    d.stride = w;
    d.sliceH = h;
    using GetInputFormatFn = AMediaFormat* (*)(AMediaCodec*);
    auto getInputFormat = (GetInputFormatFn)dlsym(RTLD_DEFAULT, "AMediaCodec_getInputFormat");
    if (getInputFormat) {
        if (AMediaFormat* inf = getInputFormat(d.codec)) {
            int32_t s = 0, sh = 0;
            if (AMediaFormat_getInt32(inf, "stride", &s) && s >= w) d.stride = s;
            if (AMediaFormat_getInt32(inf, "slice-height", &sh) && sh >= h) d.sliceH = sh;
            AMediaFormat_delete(inf);
        }
    }
    Logger.info("encoder ready: {}x{} @{}fps {} kbps, stride {} sliceHeight {}", w, h, fps, bitrate / 1000, d.stride, d.sliceH);

    d.muxer = AMediaMuxer_new(d.fd, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4);
    if (!d.muxer) { Logger.error("cannot create mp4 muxer"); return nullptr; }

    d.worker = std::thread([p = r.get()] { p->d->Run(); });
    return r;
}

bool Recorder::PushFrame(const uint8_t* rgba, int64_t ptsUs) {
    Impl& i = *d;
    size_t bytes = (size_t)i.w * i.h * 4;
    std::lock_guard<std::mutex> lk(i.m);
    if (i.stopping || i.q.size() >= 4) { i.dropped++; return false; }
    Frame f;
    if (!i.pool.empty()) { f.rgba = std::move(i.pool.back()); i.pool.pop_back(); }
    f.rgba.resize(bytes);
    std::memcpy(f.rgba.data(), rgba, bytes);
    f.ptsUs = ptsUs;
    i.q.push_back(std::move(f));
    i.pushed++;
    i.cv.notify_one();
    return true;
}

void Recorder::Finish() {
    Impl& i = *d;
    if (i.finished) return;
    i.finished = true;
    {
        std::lock_guard<std::mutex> lk(i.m);
        i.stopping = true;
    }
    i.cv.notify_all();
    if (i.worker.joinable()) i.worker.join();
    if (i.codec) {
        AMediaCodec_stop(i.codec);
        AMediaCodec_delete(i.codec);
        i.codec = nullptr;
    }
    if (i.muxer) {
        if (i.muxerStarted) AMediaMuxer_stop(i.muxer);
        AMediaMuxer_delete(i.muxer);
        i.muxer = nullptr;
    }
    if (i.fd >= 0) { close(i.fd); i.fd = -1; }
    Logger.info("recording finished: {} frames pushed, {} encoded, {} written, {} dropped", i.pushed.load(), i.encoded.load(),
                i.written.load(), i.dropped.load());
}

Recorder::~Recorder() {
    if (d && !d->finished) Finish();
}
