#include "audiotap.hpp"
#include "capture.hpp"

DEFINE_TYPE(POVRec, AudioTap);

namespace POVRec {
// Audio thread: no logging, no allocation, no Unity calls in here.
void AudioTap::OnAudioFilterRead(ArrayW<float> data, int channels) {
    if (!data || channels < 1) return;
    int total = (int)data.size();
    Capture::AudioIn(data.begin(), total / channels, channels);
}
}  // namespace POVRec
