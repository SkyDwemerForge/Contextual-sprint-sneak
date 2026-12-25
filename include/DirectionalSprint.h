#pragma once

// Lets the sprint start and go on in any direction with the weapon drawn, when True Directional
// Movement (TDM) is in its vanilla style. TDM is optional: without it, nothing here acts.
//
// How it works and why: specs/003-sprint-any-direction/research.md. SprintDirection.h decides when.

namespace DirectionalSprint {
    // Requests the TDM API. Called once, when the game data is loaded.
    void Init();

    // Reads the option that turns this on or off. Called with Init and after each save load.
    void LoadSettings();

    // Called once per input poll, after the game dispatched the frame's events.
    void AfterInput();

    // Forgets the current sprint and gives back what was changed. Called after each save load.
    void Reset();
}
