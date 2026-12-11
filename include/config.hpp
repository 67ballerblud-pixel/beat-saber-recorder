#pragma once
#include <set>
#include <string>

struct PovConfig {
    bool autoRecord = false;   // master switch: record automatically when a level starts
    bool thirdPerson = false;  // false = first person (head), true = third-person camera
    float fov = 90.0f;         // vertical field of view of the recording camera
    float fps = 60.0f;         // recording frame rate
    float height = 1080.0f;    // recording height in pixels (16:9)
    std::set<std::string> skipLevels;  // per-song toggle: levels the player turned recording OFF for
};

PovConfig& Cfg();
void LoadConfig();
void SaveConfig();
