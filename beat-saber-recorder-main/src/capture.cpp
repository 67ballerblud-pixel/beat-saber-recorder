#include "capture.hpp"
#include "config.hpp"
#include "logging.hpp"
#include "audiotap.hpp"
#include "recorder.hpp"
#include "smoothing.hpp"
#include "stream.hpp"

#include "beatsaber-hook/shared/utils/typedefs-wrappers.hpp"
#include "UnityEngine/AudioListener.hpp"
#include "UnityEngine/AudioSettings.hpp"
#include "UnityEngine/Camera.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Graphics.hpp"
#include "UnityEngine/ImageConversion.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/Quaternion.hpp"
#include "UnityEngine/Rect.hpp"
#include "UnityEngine/Resources.hpp"
#include "UnityEngine/RenderTexture.hpp"
#include "UnityEngine/RenderTextureFormat.hpp"
#include "UnityEngine/StereoTargetEyeMask.hpp"
#include "UnityEngine/Texture2D.hpp"
#include "UnityEngine/TextureFormat.hpp"
#include "UnityEngine/Time.hpp"
#include "UnityEngine/Transform.hpp"
#include "UnityEngine/Vector3.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <memory>
#include <type_traits>
#include <mutex>
#include <exception>
#include <thread>

namespace {
bool g_active = false;
bool g_menu = false;  // the current recording was started from the menu
bool g_pending = false;
int g_setupTries = 0;
std::string g_label;

std::shared_ptr<Recorder> g_rec;
SafePtrUnity<POVRec::AudioTap> g_tap;

// The audio thread reads g_sink; the main thread changes it. The mutex keeps a recorder alive
// for as long as an audio callback is inside PushAudio. nullptr = audio is not being recorded
// (not armed yet, paused, or finished).
std::mutex g_sinkM;
Recorder* g_sink = nullptr;
void SetSink(Recorder* r) {
    std::lock_guard<std::mutex> lk(g_sinkM);
    g_sink = r;
}
SafePtrUnity<UnityEngine::GameObject> g_go;
SafePtrUnity<UnityEngine::Camera> g_cam;
SafePtrUnity<UnityEngine::RenderTexture> g_rt;
SafePtrUnity<UnityEngine::Texture2D> g_tex;

bool g_wantRec = true;   // write an mp4
bool g_wantLive = false; // feed the browser live view
bool g_liveDirect = false;  // live-only: the main render texture already has the live view size
SafePtrUnity<UnityEngine::RenderTexture> g_srt;  // small render texture for the live view (when recording too)
SafePtrUnity<UnityEngine::Texture2D> g_stex;
int g_sw = 0, g_sh = 0;
double g_lastLive = -1e9;
double g_poseLog = 0.0;
PoseSmoother g_smooth;     // low-pass filter on the first-person camera pose
double g_lastPoseT = 0.0;  // g_elapsed at the previous pose update  // g_elapsed of the last pose log line
int g_w = 0, g_h = 0;
float g_fps = 60.0f;
float g_last = -1.0f;      // realtime of the previous Tick
double g_elapsed = 0.0;    // un-paused recording time in seconds
double g_lastCap = -1e9;   // g_elapsed at the last captured frame

int EvenAtLeast(double v) {
    int i = (int)std::lround(v);
    i = std::max(i, 2);
    return i & ~1;
}

std::string MakePath() {
    std::string safe;
    for (char c : g_label) {
        if (std::isalnum((unsigned char)c)) safe += c;
        else if (c == ' ' || c == '-' || c == '_') safe += '_';
        if (safe.size() >= 40) break;
    }
    if (safe.empty()) safe = "level";
    char ts[32];
    std::time_t t = std::time(nullptr);
    std::strftime(ts, sizeof ts, "%Y%m%d_%H%M%S", std::localtime(&t));
    // The Quest gallery reads recordings from this folder.
    std::string dir = "/sdcard/Oculus/VideoShots";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir + "/POVRec_" + safe + "_" + ts + ".mp4";
}

void Teardown() {
    SetSink(nullptr);
    if (g_tap) UnityEngine::Object::Destroy(g_tap.ptr());
    g_tap.clear();
    if (g_go) UnityEngine::Object::Destroy(g_go.ptr());
    if (g_cam) g_cam->set_targetTexture(nullptr);
    if (g_rt) {
        g_rt->Release();
        UnityEngine::Object::Destroy(g_rt.ptr());
    }
    if (g_tex) UnityEngine::Object::Destroy(g_tex.ptr());
    if (g_srt) {
        g_srt->Release();
        UnityEngine::Object::Destroy(g_srt.ptr());
    }
    if (g_stex) UnityEngine::Object::Destroy(g_stex.ptr());
    g_srt.clear();
    g_stex.clear();
    g_go.clear();
    g_cam.clear();
    g_rt.clear();
    g_tex.clear();
}

// Instantiate() may hand back a plain pointer or a wrapper depending on the cordl version.
template <class T>
auto RawPtr(T p) {
    if constexpr (std::is_pointer_v<T>) return p;
    else return p.ptr();
}

// Puts the audio tap next to the active AudioListener so we can hear the final mix.
void AttachTap() {
    auto listeners = UnityEngine::Resources::FindObjectsOfTypeAll<UnityEngine::AudioListener*>();
    UnityEngine::AudioListener* pick = nullptr;
    for (auto l : listeners) {
        if (l && l->get_isActiveAndEnabled() && (!g_go || l->get_gameObject()->GetInstanceID() != g_go->GetInstanceID())) {
            pick = l;
            break;
        }
    }
    if (!pick) {
        Logger.warn("no active AudioListener found, the recording will have no sound");
        return;
    }
    auto go = pick->get_gameObject();
    auto tap = go->AddComponent<POVRec::AudioTap*>();
    g_tap.emplace(tap);
    Logger.info("audio tap attached to '{}'", static_cast<std::string>(go->get_name()));
}

// Returns true when finished (successfully or not); false to retry next frame.
bool TrySetup() {
    auto mainCam = UnityEngine::Camera::get_main();
    if (!mainCam) {
        if (++g_setupTries > 600) {
            Logger.error("no gameplay camera found, giving up on this recording");
            g_active = false;
            g_pending = false;
            return true;
        }
        return false;
    }

    const PovConfig& c = Cfg();
    g_sh = EvenAtLeast(std::clamp(c.liveHeight, 180.0f, 720.0f));
    g_sw = EvenAtLeast(g_sh * 16.0 / 9.0);
    g_liveDirect = false;
    if (g_wantRec) {
        g_fps = std::clamp(c.fps, 30.0f, 90.0f);
        g_h = EvenAtLeast(c.height);
        g_w = EvenAtLeast(g_h * 16.0 / 9.0);
        auto path = MakePath();
        g_rec = Recorder::Create(path, g_w, g_h, (int)g_fps, UnityEngine::AudioSettings::get_outputSampleRate());
        if (g_rec) {
            Logger.info("recording to {}", path);
        } else if (!g_wantLive) {
            Logger.error("could not start encoder, not recording this level");
            g_active = false;
            g_pending = false;
            return true;
        } else {
            Logger.warn("could not start encoder, continuing with the live view only");
        }
    }
    if (!g_rec) {
        // Live view only: render straight at the (small) live view size.
        g_fps = std::clamp(c.liveFps, 5.0f, 30.0f);
        g_w = g_sw;
        g_h = g_sh;
        g_liveDirect = true;
    }

    auto rt = UnityEngine::RenderTexture::New_ctor(g_w, g_h, 24, UnityEngine::RenderTextureFormat::ARGB32);
    auto tex = UnityEngine::Texture2D::New_ctor(g_w, g_h, UnityEngine::TextureFormat::RGBA32, false);
    if (g_wantLive && !g_liveDirect) {
        g_srt.emplace(UnityEngine::RenderTexture::New_ctor(g_sw, g_sh, 0, UnityEngine::RenderTextureFormat::ARGB32));
        g_stex.emplace(UnityEngine::Texture2D::New_ctor(g_sw, g_sh, UnityEngine::TextureFormat::RGBA32, false));
    }
    UnityEngine::GameObject* go = nullptr;
    UnityEngine::Camera* cam = nullptr;
    bool cloned = false;
    if (c.cloneCamera) {
        // A copy of the game's own camera object carries every script on it (bloom, light and
        // post-processing), so lights, glow and Chroma/Noodle environments look like in the headset.
        auto copy = UnityEngine::Object::Instantiate(mainCam->get_gameObject());
        go = RawPtr(copy);
        if (go) {
            go->set_name("POVRecorderCamera");
            go->set_tag("Untagged");  // must not be picked up as Camera.main
            if (auto al = go->GetComponent<UnityEngine::AudioListener*>()) UnityEngine::Object::DestroyImmediate(al);
            go->get_transform()->SetParent(nullptr, true);
            cam = go->GetComponent<UnityEngine::Camera*>();
            if (cam) cloned = true;
            else {
                Logger.warn("camera copy has no Camera component, using a plain camera instead");
                UnityEngine::Object::Destroy(go);
                go = nullptr;
            }
        }
    }
    if (!go) {
        go = UnityEngine::GameObject::New_ctor("POVRecorderCamera");
        cam = go->AddComponent<UnityEngine::Camera*>();
        cam->CopyFrom(mainCam);
    }
    Logger.info("recorder camera: {}", cloned ? "copy of the game camera" : "plain camera");
    g_rt.emplace(rt);
    g_tex.emplace(tex);
    g_go.emplace(go);
    g_cam.emplace(cam);

    cam->set_stereoTargetEye(UnityEngine::StereoTargetEyeMask::None);
    cam->ResetProjectionMatrix();
    cam->set_fieldOfView(std::clamp(c.fov, 40.0f, 140.0f));
    cam->set_aspect((float)g_w / (float)g_h);
    cam->set_targetTexture(rt);
    cam->set_enabled(false);  // rendered by hand, only when a frame is due

    auto t = go->get_transform();
    if (c.thirdPerson) {
        t->set_position(UnityEngine::Vector3{0.0f, 1.8f, -2.2f});
        t->LookAt(UnityEngine::Vector3{0.0f, 1.3f, 4.0f});
    }
    // First person: the pose is copied from the active main camera every captured frame
    // (SyncPose), instead of parenting, so a stale or swapped camera cannot strand the view.
    g_poseLog = 0.0;
    g_smooth.Reset();
    g_lastPoseT = 0.0;

    g_lastLive = -1e9;
    if (g_rec) AttachTap();
    SetSink(g_rec.get());
    g_pending = false;
    g_elapsed = 0.0;
    g_lastCap = -1e9;
    g_last = -1.0f;
    return true;
}

// Puts the recording camera on the player's head (first person) and logs poses every ~2 s.
void SyncPose() {
    auto src = UnityEngine::Camera::get_main();
    auto rt = g_go->get_transform();
    if (!Cfg().thirdPerson && src) {
        auto st = src->get_transform();
        auto hp = st->get_position();
        auto hq = st->get_rotation();
        float tp[3] = {hp.x, hp.y, hp.z}, tq[4] = {hq.x, hq.y, hq.z, hq.w}, op[3], oq[4];
        double dt = g_elapsed - g_lastPoseT;
        g_lastPoseT = g_elapsed;
        g_smooth.Update(tp, tq, Cfg().smoothing / 100.0f, dt, op, oq);
        rt->set_position(UnityEngine::Vector3(op[0], op[1], op[2]));
        rt->set_rotation(UnityEngine::Quaternion(oq[0], oq[1], oq[2], oq[3]));
    }
    if (g_elapsed - g_poseLog >= 2.0) {
        g_poseLog = g_elapsed;
        auto rp = rt->get_position();
        auto re = rt->get_eulerAngles();
        if (src) {
            auto st = src->get_transform();
            auto sp = st->get_position();
            auto se = st->get_eulerAngles();
            Logger.info("pose: main cam '{}' pos({:.2f},{:.2f},{:.2f}) rot({:.0f},{:.0f},{:.0f}) | rec pos({:.2f},{:.2f},{:.2f}) rot({:.0f},{:.0f},{:.0f}) fov {:.0f}",
                        static_cast<std::string>(src->get_name()), sp.x, sp.y, sp.z, se.x, se.y, se.z, rp.x, rp.y,
                        rp.z, re.x, re.y, re.z, g_cam->get_fieldOfView());
        } else {
            Logger.info("pose: no main camera right now; rec pos({:.2f},{:.2f},{:.2f})", rp.x, rp.y, rp.z);
        }
    }
}

// Copies a render texture into a CPU texture. RenderTexture.active is normally null (the screen),
// so it must never be unwrapped unchecked: that throws a NullException, which aborts the game.
void ReadBack(UnityEngine::RenderTexture* from, UnityEngine::Texture2D* to, int w, int h) {
    auto prev = UnityEngine::RenderTexture::get_active();
    UnityEngine::RenderTexture::set_active(from);
    to->ReadPixels(UnityEngine::Rect(0.0f, 0.0f, (float)w, (float)h), 0, 0, false);
    if (prev) UnityEngine::RenderTexture::set_active(prev.ptr());
    else UnityEngine::RenderTexture::set_active(nullptr);
}

void CaptureFrame() {
    if (!g_cam || !g_rt || !g_tex || (!g_rec && !g_wantLive)) {
        // The scene went away underneath us.
        Capture::End();
        return;
    }
    bool needRec = g_rec != nullptr;
    // Nobody watching? Then the live view costs nothing: no render, no readback.
    bool needLive = g_wantLive && Stream::HasClients() &&
                    (g_liveDirect || g_elapsed - g_lastLive >= 1.0 / std::clamp(Cfg().liveFps, 5.0f, 30.0f));
    if (!needRec && !needLive) return;

    if (g_go) SyncPose();
    g_cam->Render();
    ReadBack(g_rt.ptr(), g_tex.ptr(), g_w, g_h);

    if (needRec) {
        void* px = static_cast<void*>(g_tex->GetWritableImageData(0).m_value);
        if (px) g_rec->PushFrame(static_cast<const uint8_t*>(px), (int64_t)(g_elapsed * 1e6));
    }
    if (needLive) {
        UnityEngine::Texture2D* src = g_tex.ptr();
        if (!g_liveDirect) {
            if (!g_srt || !g_stex) return;
            UnityEngine::Graphics::Blit(g_rt.ptr(), g_srt.ptr());  // shrink for the browser
            ReadBack(g_srt.ptr(), g_stex.ptr(), g_sw, g_sh);
            src = g_stex.ptr();
        }
        auto jpg = UnityEngine::ImageConversion::EncodeToJPG(src, 55);
        if (jpg) Stream::PushJpeg(jpg.begin(), (size_t)jpg.size());
        g_lastLive = g_elapsed;
    }
}
}  // namespace

namespace Capture {
bool Active() { return g_active; }
bool InMenu() { return g_active && g_menu; }

void AudioIn(const float* interleaved, int frames, int channels) {
    std::lock_guard<std::mutex> lk(g_sinkM);
    if (g_sink) g_sink->PushAudio(interleaved, frames, channels);
}

void Begin(const std::string& label, bool record, bool live, bool menu) {
    if (g_active) End();
    g_menu = menu;
    g_label = label;
    g_wantRec = record;
    g_wantLive = live;
    g_active = true;
    g_pending = true;
    g_setupTries = 0;
}

static void TickImpl(bool paused);

// Any exception thrown here would terminate the game, so stop the recording instead.
void Tick(bool paused) {
    try {
        TickImpl(paused);
    } catch (const std::exception& e) {
        Logger.error("recording stopped after an error: {}", e.what());
        End();
    } catch (...) {
        Logger.error("recording stopped after an unknown error");
        End();
    }
}

static void TickImpl(bool paused) {
    if (!g_active) return;
    float now = UnityEngine::Time::get_realtimeSinceStartup();
    float dt = g_last < 0.0f ? 0.0f : now - g_last;
    g_last = now;
    if (dt < 0.0f || dt > 0.5f) dt = 0.0f;

    if (g_pending && !TrySetup()) return;
    if (!g_active || g_pending) return;
    // Paused time is cut from the video, so cut it from the audio too.
    SetSink(paused ? nullptr : g_rec.get());
    if (paused) return;

    g_elapsed += dt;
    // Pace the capture against a fixed schedule. The old code restarted the timer at every capture,
    // which throws away the leftover time: on a 90 Hz game a 60 fps request came out at 45 fps
    // (every second game frame), and on 72 Hz it came out at 36.
    double period = 1.0 / g_fps;
    if (g_elapsed - g_lastCap < period - 0.002) return;  // 2 ms slack: a hair early beats skipping a frame
    g_lastCap += period;
    if (g_elapsed - g_lastCap > period) g_lastCap = g_elapsed;  // fell behind: resync instead of bursting
    CaptureFrame();
}

void End() {
    if (!g_active && !g_rec) return;
    g_active = false;
    g_pending = false;
    SetSink(nullptr);
    Teardown();
    if (g_rec) {
        auto rec = std::move(g_rec);
        g_rec.reset();
        std::thread([rec] { rec->Finish(); }).detach();
    }
}
}  // namespace Capture
