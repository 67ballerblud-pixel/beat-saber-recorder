#include "config.hpp"
#include "logging.hpp"

#include <filesystem>
#include <fstream>
#include <string>

static const char* kDir = "/sdcard/ModData/com.beatgames.beatsaber/Configs";
static const char* kFile = "/sdcard/ModData/com.beatgames.beatsaber/Configs/povrec.cfg";

PovConfig& Cfg() {
    static PovConfig c;
    return c;
}

void LoadConfig() {
    std::ifstream in(kFile);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        try {
            if (k == "autoRecord") Cfg().autoRecord = v == "1";
            else if (k == "cloneCamera") Cfg().cloneCamera = v == "1";
            else if (k == "liveView") Cfg().liveView = v == "1";
            else if (k == "liveFps") Cfg().liveFps = std::stof(v);
            else if (k == "liveHeight") Cfg().liveHeight = std::stof(v);
            else if (k == "livePort") Cfg().livePort = std::stoi(v);
            else if (k == "thirdPerson") Cfg().thirdPerson = v == "1";
            else if (k == "smoothing") Cfg().smoothing = std::stof(v);
            else if (k == "fov") Cfg().fov = std::stof(v);
            else if (k == "fps") Cfg().fps = std::stof(v);
            else if (k == "height") Cfg().height = std::stof(v);
            else if (k == "skip" && !v.empty()) Cfg().skipLevels.insert(v);
        } catch (...) {}
    }
}

void SaveConfig() {
    std::error_code ec;
    std::filesystem::create_directories(kDir, ec);
    std::ofstream out(kFile, std::ios::trunc);
    if (!out) { Logger.warn("could not write config"); return; }
    out << "autoRecord=" << (Cfg().autoRecord ? 1 : 0) << "\n"
        << "cloneCamera=" << (Cfg().cloneCamera ? 1 : 0) << "\n"
        << "liveView=" << (Cfg().liveView ? 1 : 0) << "\n"
        << "liveFps=" << Cfg().liveFps << "\n"
        << "liveHeight=" << Cfg().liveHeight << "\n"
        << "livePort=" << Cfg().livePort << "\n"
        << "thirdPerson=" << (Cfg().thirdPerson ? 1 : 0) << "\n"
        << "smoothing=" << Cfg().smoothing << "\n"
        << "fov=" << Cfg().fov << "\n"
        << "fps=" << Cfg().fps << "\n"
        << "height=" << Cfg().height << "\n";
    for (auto& id : Cfg().skipLevels) out << "skip=" << id << "\n";
}
