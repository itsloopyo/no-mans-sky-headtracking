// Dev builds only (NMSHT_DEV_INPUT): the game takes its keyboard and mouse from a
// command file instead of the real devices, so a test session can run in the background.

#include "pch.h"

#include "core/debug_log.h"

#include <cameraunlock/hooks/hook_manager.h>

#define CAMERAUNLOCK_ISOLATED_INPUT_IMPLEMENTATION
#include <cameraunlock/dev/isolated_input.h>

namespace NMSHT {

// Switched on by the command file being there, beside the mod, when the game starts.
// Without it a dev build answers to the real keyboard like any other.
void StartIsolatedInputIfAsked(const std::wstring& modDir) {
    const std::wstring commandFile = modDir + L"\\CameraUnlockInput.txt";
    if (GetFileAttributesW(commandFile.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    auto& hooks = cameraunlock::hooks::HookManager::Instance();
    if (hooks.Initialize() != cameraunlock::hooks::HookStatus::Ok && !hooks.IsInitialized()) {
        HT_LOG("ERROR: isolated input was asked for and MinHook did not initialise");
        return;
    }
    if (!cameraunlock::dev::StartIsolatedInput(commandFile, [](const char* text) { HT_LOG("%s", text); })) {
        HT_LOG("ERROR: isolated input was asked for and could not be installed");
    }
}

}  // namespace NMSHT
