// POV Recorder - stage 1: proves the build, loading and hooking work on 1.40.8.
// Recording, FOV, third person and the per-song toggle get added on top of this.
#include "scotland2/shared/modloader.h"
#include "beatsaber-hook/shared/utils/hooking.hpp"
#include "beatsaber-hook/shared/utils/il2cpp-functions.hpp"
#include "GlobalNamespace/MainMenuViewController.hpp"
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

MOD_EXTERN_FUNC void setup(CModInfo* info) noexcept {
    *info = modInfo.to_c();
    Paper::Logger::RegisterFileContextId(MOD_ID);
    Logger.info("POV Recorder setup");
}

MOD_EXTERN_FUNC void late_load() noexcept {
    il2cpp_functions::Init();
    INSTALL_HOOK(Logger, MainMenu_DidActivate);
    Logger.info("POV Recorder loaded");
}
