#pragma once
#include "beatsaber-hook/shared/utils/il2cpp-utils.hpp"
#include "custom-types/shared/macros.hpp"
#include "UnityEngine/MonoBehaviour.hpp"

// Unity calls OnAudioFilterRead on the audio thread for a component that sits on the same
// GameObject as the active AudioListener. The data is the final mix (music + hit sounds + effects)
// that the player hears. We only read it; the buffer is passed through untouched.
DECLARE_CLASS_CODEGEN(POVRec, AudioTap, UnityEngine::MonoBehaviour) {
    DECLARE_INSTANCE_METHOD(void, OnAudioFilterRead, ArrayW<float> data, int channels);
};
