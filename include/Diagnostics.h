#pragma once

// Debug-only diagnostics: records whether the game recognizes the sprint and sneak started by this
// mod the same way as the ones started by the game's own keys. Compiled only with SSC_DIAGNOSTICS
// (CMake Debug configuration). It observes only: apart from the reference mode, which the user turns
// on, nothing here changes what reaches the game.
//
// Log format: specs/002-sprint-sneak-recognition/contracts/diagnostic-log.md, read by
// tools/compare_recognition.py.

#ifdef SSC_DIAGNOSTICS

    #include <string_view>

    #include "PCH.h"

namespace Diagnostics {
    enum class TestMode {
        Ssc,  // the mod works as usual
        Ref   // the game's keys work and the mod's actions are ignored
    };

    [[nodiscard]] bool IsReference();
    [[nodiscard]] std::string_view ModeName();

    // The game version these diagnostics were checked on. Address Library ids that the mod itself
    // does not use are only resolved here, because a missing id closes the game.
    [[nodiscard]] bool IsConfirmedRuntime();

    // Reads the test mode and scenario. Called when the game data is loaded and after each save load.
    // A sprint held by the mod is released before switching modes.
    void LoadMode();

    // Finds the game's IsSprinting condition. Called once, when the game data is loaded.
    void CacheForms();

    // Called once per input poll, before the frame's events and before the mod sends anything.
    void OnPoll();

    // Called by the CanProcess hooks with the result they are about to return.
    void OnCanProcess(const RE::InputEvent* a_event, bool a_accepted);

    // An Input Manager action that the reference mode ignored.
    void OnActionIgnored(int a_id);

    void InstallHooks();
}

#endif
