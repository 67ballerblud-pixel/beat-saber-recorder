#pragma once
#include <algorithm>
#include <cmath>

// Low-pass filter for the recorder camera pose, so small head movements do not shake the video.
// Plain floats only (no Unity types), so the maths can be tested on a PC.
struct PoseSmoother {
    bool init = false;
    float p[3] = {0, 0, 0};     // smoothed position
    float q[4] = {0, 0, 0, 1};  // smoothed rotation (x, y, z, w)

    void Reset() { init = false; }

    // tp/tq = where the head is now. smooth01: 0 = follow exactly, 1 = very floaty.
    // dt = seconds since the previous call. Result is written to outP/outQ.
    void Update(const float tp[3], const float tq[4], float smooth01, double dt, float outP[3], float outQ[4]) {
        smooth01 = std::clamp(smooth01, 0.0f, 1.0f);
        auto snap = [&] {
            for (int i = 0; i < 3; i++) p[i] = tp[i];
            for (int i = 0; i < 4; i++) q[i] = tq[i];
            init = true;
        };
        if (!init || smooth01 <= 0.001f || dt <= 0.0 || dt > 0.5) {
            snap();  // first frame, smoothing off, or a long gap (pause, stall)
        } else {
            float dot = q[0] * tq[0] + q[1] * tq[1] + q[2] * tq[2] + q[3] * tq[3];
            float angleDeg = 2.0f * std::acos(std::min(1.0f, std::fabs(dot))) * 57.29578f;
            float dx = tp[0] - p[0], dy = tp[1] - p[1], dz = tp[2] - p[2];
            if (angleDeg > 100.0f || dx * dx + dy * dy + dz * dz > 4.0f) {
                snap();  // the game teleported or spun the player (e.g. a Noodle player track): do not swoop
            } else {
                float tau = smooth01 * 0.6f;  // seconds of lag at 100 %
                float a = 1.0f - std::exp(-(float)dt / tau);
                for (int i = 0; i < 3; i++) p[i] += (tp[i] - p[i]) * a;
                float s = dot < 0.0f ? -1.0f : 1.0f;  // take the short way round
                for (int i = 0; i < 4; i++) q[i] += (s * tq[i] - q[i]) * a;
                float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
                if (n > 1e-6f) for (int i = 0; i < 4; i++) q[i] /= n;
            }
        }
        for (int i = 0; i < 3; i++) outP[i] = p[i];
        for (int i = 0; i < 4; i++) outQ[i] = q[i];
    }
};
