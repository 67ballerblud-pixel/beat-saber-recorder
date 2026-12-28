#pragma once
#include <string>

// Owns the recording camera and drives the encoder. All functions are main-thread only.
namespace Capture {
// Arms a recording. The camera and encoder are created on the first Tick() once the
// gameplay camera exists, which is before the song itself starts.
// record = write an mp4, live = feed the browser live view (either or both).
// menu = started by hand from the menu (ticked by the menu ticker instead of the level).
void Begin(const std::string& label, bool record = true, bool live = false, bool menu = false);
// Call once per frame. Does nothing unless a recording is armed.
void Tick(bool paused);
// Stops the recording; the mp4 is finalized on a background thread.
void End();
bool Active();
// True while a recording started from the menu is running.
bool InMenu();
// Audio thread entry point: interleaved float samples of the final mix. Cheap and thread-safe.
void AudioIn(const float* interleaved, int frames, int channels);
}  // namespace Capture
