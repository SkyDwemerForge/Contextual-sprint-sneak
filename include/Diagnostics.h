#pragma once

// Debug-only diagnostics: records whether the game recognizes the sprint and sneak started by this
// mod the same way as the ones started by the game's own keys. Compiled only with SSC_DIAGNOSTICS
// (CMake Debug configuration). It observes only: apart from the reference mode, which the user turns
// on, nothing here changes what reaches the game.
//
// Log format: specs/002-sprint-sneak-recognition/contracts/diagnostic-log.md, read by
// tools/compare_recognition.py.

#ifdef SSC_DIAGNOSTICS

    #include <cstdint>
    #include <optional>
    #include <string_view>

    #include "PCH.h"
    #include "SprintDirection.h"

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

    // What the sprint in any direction (DirectionalSprint.h) read and did in one frame.
    struct DirectionSample {
        SSC::SprintDirection::Phase phase{};
        float rawX = 0.0f;
        float rawY = 0.0f;
        bool sprinting = false;
        bool sprintWanted = false;
        std::uint32_t attack = 0;
        std::optional<bool> lock;      // TDM_LockRotation, if the graph has it
        std::optional<bool> accepted;  // whether TDM took the forward direction, if one was sent
        std::uint32_t mode = 0;        // TDM_API::DirectionalMovementMode
        const char* blockedBy = "none";
    };

    // Called once per frame. Logs phase changes, and then every 100 ms outside Idle or while a sprint
    // is wanted. Format: specs/003-sprint-any-direction/contracts/tdm-integration.md.
    void OnDirection(const RE::PlayerCharacter* a_player, const DirectionSample& a_sample);

    void InstallHooks();
}

#endif
