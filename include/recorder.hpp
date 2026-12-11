#pragma once
// Native H.264 / MP4 encoder built on the Android NDK media API (MediaCodec + MediaMuxer).
// Frames are pushed as tightly packed RGBA (bottom-up, as Unity's ReadPixels returns them);
// conversion to NV12 and encoding happen on a worker thread.
#include <cstdint>
#include <memory>
#include <string>

class Recorder {
public:
    // w and h must be even. Returns nullptr (and logs why) if the encoder could not be set up.
    static std::shared_ptr<Recorder> Create(const std::string& path, int w, int h, int fps, int sampleRate);
    ~Recorder();

    // Copies the frame. Returns false if it was dropped because the encoder is behind.
    bool PushFrame(const uint8_t* rgba, int64_t ptsUs);

    // Audio: interleaved float samples from the audio thread (any channel count, converted to
    // stereo). Thread-safe, cheap. Silently ignored if the audio encoder is not running.
    void PushAudio(const float* interleaved, int frames, int channels);

    // Flushes the encoder and finalizes the mp4. Blocking; call from a background thread.
    void Finish();

private:
    Recorder();
    struct Impl;
    std::unique_ptr<Impl> d;
};
