#pragma once

struct PovConfig {
    bool autoRecord = false;   // start recording automatically when a level starts
    bool thirdPerson = false;  // false = first person (head), true = third-person camera
    float fov = 90.0f;         // vertical field of view of the recording camera
    float fps = 60.0f;         // recording frame rate
    float height = 1080.0f;    // recording height in pixels (16:9)
};

PovConfig& Cfg();
void LoadConfig();
void SaveConfig();
