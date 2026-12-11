// POV Recorder - stage 2: mod loads, hooks work, and there is a settings menu
// (Settings > Mod Settings > POV Recorder). Recording itself comes next.
#include "scotland2/shared/modloader.h"
#include "beatsaber-hook/shared/utils/hooking.hpp"
#include "beatsaber-hook/shared/utils/il2cpp-functions.hpp"
#include "GlobalNamespace/MainMenuViewController.hpp"
#include "HMUI/ViewController.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Transform.hpp"
#include "bsml/shared/BSML.hpp"
#include "bsml/shared/BSML-Lite.hpp"
#include "config.hpp"
#include "logging.hpp"

#ifndef MOD_EXTERN_FUNC
#define MOD_EXTERN_FUNC extern "C" __attribute__((visibility("default")))
#endif

static modloader::ModInfo modInfo{MOD_ID, VERSION, 0};

MAKE_HOOK_MATCH(MainMenu_DidActivate, &GlobalNamespace::MainMenuViewController::DidActivate, void,
                GlobalNamespace::MainMenuViewController* self, bool firstActivation, bool addedToHierarchy,
                bool screenSystemEnabling) {
    MainMenu_DidActivate(self, firstActivation, addedToHierarchy, screenSystemEnabling);
    if (firstActivation) Logger.info("POV Recorder: main menu reached, hooks work");
}

static void SettingsDidActivate(HMUI::ViewController* self, bool firstActivation, bool addedToHierarchy,
                                bool screenSystemDisabling) {
    if (!firstActivation) return;
    auto t = BSML::Lite::CreateVerticalLayoutGroup(self->get_transform())->get_transform();
    BSML::Lite::CreateToggle(t, "Auto-record when a level starts", Cfg().autoRecord, [](bool v) {
        Cfg().autoRecord = v;
        SaveConfig();
    });
    BSML::Lite::CreateToggle(t, "Third-person camera (off = first person)", Cfg().thirdPerson, [](bool v) {
        Cfg().thirdPerson = v;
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

MOD_EXTERN_FUNC void setup(CModInfo* info) noexcept {
    *info = modInfo.to_c();
    Paper::Logger::RegisterFileContextId(MOD_ID);
    Logger.info("POV Recorder setup");
}

MOD_EXTERN_FUNC void late_load() noexcept {
    il2cpp_functions::Init();
    LoadConfig();
    INSTALL_HOOK(Logger, MainMenu_DidActivate);
    BSML::Register::RegisterSettingsMenu("POV Recorder", SettingsDidActivate, false);
    Logger.info("POV Recorder loaded");
}
