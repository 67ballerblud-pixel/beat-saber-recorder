#include "capture.hpp"
#include "config.hpp"
#include "logging.hpp"
#include "recorder.hpp"

#include "beatsaber-hook/shared/utils/typedefs-wrappers.hpp"
#include "UnityEngine/Camera.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/Rect.hpp"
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
#include <exception>
#include <thread>

namespace {
bool g_active = false;
bool g_pending = false;
int g_setupTries = 0;
std::string g_label;

std::shared_ptr<Recorder> g_rec;
SafePtrUnity<UnityEngine::GameObject> g_go;
SafePtrUnity<UnityEngine::Camera> g_cam;
SafePtrUnity<UnityEngine::RenderTexture> g_rt;
SafePtrUnity<UnityEngine::Texture2D> g_tex;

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
    if (g_go) UnityEngine::Object::Destroy(g_go.ptr());
    if (g_cam) g_cam->set_targetTexture(nullptr);
    if (g_rt) {
        g_rt->Release();
        UnityEngine::Object::Destroy(g_rt.ptr());
    }
    if (g_tex) UnityEngine::Object::Destroy(g_tex.ptr());
    g_go.clear();
    g_cam.clear();
    g_rt.clear();
    g_tex.clear();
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
    g_fps = std::clamp(c.fps, 30.0f, 90.0f);
    g_h = EvenAtLeast(c.height);
    g_w = EvenAtLeast(g_h * 16.0 / 9.0);

    auto path = MakePath();
    g_rec = Recorder::Create(path, g_w, g_h, (int)g_fps);
    if (!g_rec) {
        Logger.error("could not start encoder, not recording this level");
        g_active = false;
        g_pending = false;
        return true;
    }
    Logger.info("recording to {}", path);

    auto rt = UnityEngine::RenderTexture::New_ctor(g_w, g_h, 24, UnityEngine::RenderTextureFormat::ARGB32);
    auto tex = UnityEngine::Texture2D::New_ctor(g_w, g_h, UnityEngine::TextureFormat::RGBA32, false);
    auto go = UnityEngine::GameObject::New_ctor("POVRecorderCamera");
    auto cam = go->AddComponent<UnityEngine::Camera*>();
    g_rt.emplace(rt);
    g_tex.emplace(tex);
    g_go.emplace(go);
    g_cam.emplace(cam);

    cam->CopyFrom(mainCam);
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
    } else {
        t->SetParent(mainCam->get_transform(), false);
    }

    g_pending = false;
    g_elapsed = 0.0;
    g_lastCap = -1e9;
    g_last = -1.0f;
    return true;
}

void CaptureFrame() {
    if (!g_cam || !g_rt || !g_tex || !g_rec) {
        // The scene went away underneath us.
        Capture::End();
        return;
    }
    g_cam->Render();
    // RenderTexture.active is normally null (the screen), so never call .ptr() on it unchecked:
    // that throws a NullException, which aborted the whole game.
    auto prev = UnityEngine::RenderTexture::get_active();
    UnityEngine::RenderTexture::set_active(g_rt.ptr());
    g_tex->ReadPixels(UnityEngine::Rect(0.0f, 0.0f, (float)g_w, (float)g_h), 0, 0, false);
    if (prev) UnityEngine::RenderTexture::set_active(prev.ptr());
    else UnityEngine::RenderTexture::set_active(nullptr);

    void* px = static_cast<void*>(g_tex->GetWritableImageData(0).m_value);
    if (!px) return;
    g_rec->PushFrame(static_cast<const uint8_t*>(px), (int64_t)(g_elapsed * 1e6));
}
}  // namespace

namespace Capture {
bool Active() { return g_active; }

void Begin(const std::string& label) {
    if (g_active) End();
    g_label = label;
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
    if (paused) return;

    g_elapsed += dt;
    if (g_elapsed - g_lastCap < 1.0 / g_fps) return;
    g_lastCap = g_elapsed;
    CaptureFrame();
}

void End() {
    if (!g_active && !g_rec) return;
    g_active = false;
    g_pending = false;
    Teardown();
    if (g_rec) {
        auto rec = std::move(g_rec);
        g_rec.reset();
        std::thread([rec] { rec->Finish(); }).detach();
    }
}
}  // namespace Capture
