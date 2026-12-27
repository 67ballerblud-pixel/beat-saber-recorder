// POV Recorder
//   - Settings > Mod Settings > POV Recorder: auto-record, camera mode, FOV, fps, height
//   - Song select > Gameplay Setup > "POV Recorder" tab: per-song on/off toggle
//   - Recording starts as the level loads and is saved to /sdcard/Oculus/VideoShots
#include "scotland2/shared/modloader.h"
#include "beatsaber-hook/shared/utils/hooking.hpp"
#include "beatsaber-hook/shared/utils/il2cpp-functions.hpp"
#include "beatsaber-hook/shared/utils/typedefs-wrappers.hpp"
#include "GlobalNamespace/AudioTimeSyncController.hpp"
#include "GlobalNamespace/BeatmapLevel.hpp"
#include "GlobalNamespace/MainMenuViewController.hpp"
#include "GlobalNamespace/StandardLevelDetailView.hpp"
#include "HMUI/ViewController.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Transform.hpp"
#include "bsml/shared/BSML.hpp"
#include "bsml/shared/BSML-Lite.hpp"
#include "custom-types/shared/register.hpp"
#include "capture.hpp"
#include "stream.hpp"
#include "TMPro/TextMeshProUGUI.hpp"
#include "config.hpp"
#include "logging.hpp"

#ifndef MOD_EXTERN_FUNC
#define MOD_EXTERN_FUNC extern "C" __attribute__((visibility("default")))
#endif

static modloader::ModInfo modInfo{MOD_ID, VERSION, 0};

// ---- currently highlighted level (for the per-song toggle) ----
static std::string g_levelId;
static std::string g_songName;
static SafePtrUnity<BSML::ToggleSetting> g_songToggle;
static bool g_updatingUI = false;

static bool SongEnabled() { return !g_levelId.empty() && !Cfg().skipLevels.count(g_levelId); }

static void RefreshSongToggle() {
    if (!g_songToggle) return;
    g_updatingUI = true;
    g_songToggle->set_Value(SongEnabled());
    g_updatingUI = false;
}

MAKE_HOOK_MATCH(MainMenu_DidActivate, &GlobalNamespace::MainMenuViewController::DidActivate, void,
                GlobalNamespace::MainMenuViewController* self, bool firstActivation, bool addedToHierarchy,
                bool screenSystemEnabling) {
    MainMenu_DidActivate(self, firstActivation, addedToHierarchy, screenSystemEnabling);
    if (firstActivation) Logger.info("POV Recorder: main menu reached, hooks work");
}

MAKE_HOOK_MATCH(DetailView_RefreshContent, &GlobalNamespace::StandardLevelDetailView::RefreshContent, void,
                GlobalNamespace::StandardLevelDetailView* self) {
    DetailView_RefreshContent(self);
    auto level = self->_beatmapLevel;
    if (level) {
        g_levelId = static_cast<std::string>(level->levelID);
        g_songName = static_cast<std::string>(level->songName);
        RefreshSongToggle();
    }
}

// The level scene is loading: arm the recording now so it is running before the first note.
MAKE_HOOK_MATCH(AudioSync_Start, &GlobalNamespace::AudioTimeSyncController::Start, void,
                GlobalNamespace::AudioTimeSyncController* self) {
    AudioSync_Start(self);
    bool record = Cfg().autoRecord && !Cfg().skipLevels.count(g_levelId);
    bool live = Cfg().liveView && Stream::Running();
    if (record || live) Capture::Begin(g_songName, record, live);
}

MAKE_HOOK_MATCH(AudioSync_Update, &GlobalNamespace::AudioTimeSyncController::Update, void,
                GlobalNamespace::AudioTimeSyncController* self) {
    AudioSync_Update(self);
    if (Capture::Active()) {
        bool paused = static_cast<int32_t>(self->get_state()) == 1;  // State::Paused
        Capture::Tick(paused);
    }
}

MAKE_HOOK_MATCH(AudioSync_OnDestroy, &GlobalNamespace::AudioTimeSyncController::OnDestroy, void,
                GlobalNamespace::AudioTimeSyncController* self) {
    Capture::End();
    AudioSync_OnDestroy(self);
}

// ---- settings menu ----
static SafePtrUnity<TMPro::TextMeshProUGUI> g_urlText;

static void RefreshUrlText() {
    if (!g_urlText) return;
    std::string msg;
    if (!Cfg().liveView) msg = "Live view is off.";
    else if (!Stream::Running()) msg = "Live view could not start (is the port already in use?).";
    else if (Stream::Url().empty()) msg = "Live view is on, but no Wi-Fi address was found.";
    else msg = "Open on your PC (same Wi-Fi): " + Stream::Url();
    g_urlText->set_text(StringW(msg));
}

static void SettingsDidActivate(HMUI::ViewController* self, bool firstActivation, bool addedToHierarchy,
                                bool screenSystemDisabling) {
    if (!firstActivation) {
        RefreshUrlText();  // the Wi-Fi address can change between visits
        return;
    }
    auto t = BSML::Lite::CreateVerticalLayoutGroup(self->get_transform())->get_transform();
    BSML::Lite::CreateToggle(t, "Auto-record when a level starts", Cfg().autoRecord, [](bool v) {
        Cfg().autoRecord = v;
        SaveConfig();
    });
    BSML::Lite::CreateToggle(t, "Live view for Discord (browser)", Cfg().liveView, [](bool v) {
        Cfg().liveView = v;
        SaveConfig();
        if (v) Stream::Start(Cfg().livePort);
        else Stream::Stop();
        RefreshUrlText();
    });
    g_urlText.emplace(BSML::Lite::CreateText(t, "", 3.0f));
    RefreshUrlText();
    BSML::Lite::CreateSliderSetting(t, "Live view FPS", 5.0f, Cfg().liveFps, 5.0f, 30.0f, [](float v) {
        Cfg().liveFps = v;
        SaveConfig();
    });
    BSML::Lite::CreateSliderSetting(t, "Live view height (px)", 60.0f, Cfg().liveHeight, 180.0f, 720.0f, [](float v) {
        Cfg().liveHeight = v;
        SaveConfig();
    });
    BSML::Lite::CreateToggle(t, "Match game visuals (copy game camera)", Cfg().cloneCamera, [](bool v) {
        Cfg().cloneCamera = v;
        SaveConfig();
    });
    BSML::Lite::CreateToggle(t, "Third-person camera (off = first person)", Cfg().thirdPerson, [](bool v) {
        Cfg().thirdPerson = v;
        SaveConfig();
    });
    BSML::Lite::CreateSliderSetting(t, "Camera smoothing % (first person)", 10.0f, Cfg().smoothing, 0.0f, 100.0f, [](float v) {
        Cfg().smoothing = v;
        SaveConfig();
    });
    BSML::Lite::CreateSliderSetting(t, "Field of view", 5.0f, Cfg().fov, 60.0f, 130.0f, [](float v) {
        Cfg().fov = v;
        SaveConfig();
    });
    BSML::Lite::CreateSliderSetting(t, "Frames per second", 30.0f, Cfg().fps, 30.0f, 90.0f, [](float v) {
        Cfg().fps = v;
        SaveConfig();
    });
    BSML::Lite::CreateSliderSetting(t, "Video height (px)", 360.0f, Cfg().height, 720.0f, 1440.0f, [](float v) {
        Cfg().height = v;
        SaveConfig();
    });
}

// ---- per-song toggle (Gameplay Setup tab on the song select screen) ----
static void SongTabDidActivate(UnityEngine::GameObject* self, bool firstActivation) {
    if (firstActivation) {
        auto t = BSML::Lite::CreateVerticalLayoutGroup(self->get_transform())->get_transform();
        auto toggle = BSML::Lite::CreateToggle(t, "Record this song", SongEnabled(), [](bool v) {
            if (g_updatingUI || g_levelId.empty()) return;
            if (v) Cfg().skipLevels.erase(g_levelId);
            else Cfg().skipLevels.insert(g_levelId);
            SaveConfig();
        });
        g_songToggle.emplace(toggle);
        BSML::Lite::CreateText(t, "Only applies while auto-record is on in Mod Settings.", 3.0f);
    }
    RefreshSongToggle();
}

MOD_EXTERN_FUNC void setup(CModInfo* info) noexcept {
    *info = modInfo.to_c();
    Paper::Logger::RegisterFileContextId(MOD_ID);
    Logger.info("POV Recorder setup");
}

MOD_EXTERN_FUNC void late_load() noexcept {
    il2cpp_functions::Init();
    custom_types::Register::AutoRegister();
    LoadConfig();
    INSTALL_HOOK(Logger, MainMenu_DidActivate);
    INSTALL_HOOK(Logger, DetailView_RefreshContent);
    INSTALL_HOOK(Logger, AudioSync_Start);
    INSTALL_HOOK(Logger, AudioSync_Update);
    INSTALL_HOOK(Logger, AudioSync_OnDestroy);
    BSML::Register::RegisterSettingsMenu("POV Recorder", SettingsDidActivate, false);
    BSML::Register::RegisterGameplaySetupTab("POV Recorder", SongTabDidActivate, BSML::MenuType::Solo);
    if (Cfg().liveView) Stream::Start(Cfg().livePort);
    Logger.info("POV Recorder loaded");
}
