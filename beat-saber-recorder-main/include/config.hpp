#pragma once
#include <set>
#include <string>

struct PovConfig {
    bool autoRecord = false;   // master switch: record automatically when a level starts
    bool cloneCamera = true;   // render with a copy of the game's own camera (keeps lights, bloom, Chroma/Noodle visuals)
    bool liveView = false;     // browser live view of the recorder camera (for Discord screen share)
    float liveFps = 20.0f;     // live view frame rate
    float liveHeight = 360.0f; // live view height in pixels (16:9)
    int livePort = 8080;       // live view web server port (config file only)
    bool thirdPerson = false;  // false = first person (head), true = third-person camera
    float smoothing = 50.0f;   // first-person camera smoothing in percent: 0 = follow the head exactly, 100 = very floaty
    float fov = 90.0f;         // vertical field of view of the recording camera
    float fps = 60.0f;         // recording frame rate
    float height = 1080.0f;    // recording height in pixels (16:9)
    std::set<std::string> skipLevels;  // per-song toggle: levels the player turned recording OFF for
};

PovConfig& Cfg();
void LoadConfig();
void SaveConfig();
