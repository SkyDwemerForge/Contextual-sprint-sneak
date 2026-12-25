#pragma once

// Decides when to press Sprint again while the Sprint action is held.
//
// The game ignores a Sprint press while the player is standing still or still accelerating: in game
// logs, presses sent up to ~170 ms after movement started were ignored, and only presses 330-500 ms
// in started the sprint. So while the action is held, moving and not sprinting, the press is
// repeated at a fixed interval for a limited time after it first could have worked: the
// movement-start edge (hold recognized while standing still) or the hold itself (hold recognized
// while already moving).
//
// Invariants (specs/001-sprint-held-before-move/data-model.md):
//   - presses are at least kRetryIntervalSecs apart, and only within kRetryWindowSecs of the first;
//   - retries stop for good once the player sprints, stops moving or releases the action, so the
//     game is never fought (no stamina, overencumbered...);
//   - no press while the action is not held;
//   - no press while the game is paused (and a pause resets the edge, so the first moving frame
//     after closing a menu counts as a movement start).
//
// Standard library only: no RE/ or SKSE/ includes, so it can be unit tested without the game.

namespace SSC {
    // Movement input magnitude below this is analog stick noise, not movement.
    inline constexpr float kMoveDeadzone = 0.05f;

    // The game reports sprinting about 2 frames after an accepted press (~66 ms at 30 FPS). Retries
    // wait longer than that, so a press is never repeated while the previous one is still starting.
    inline constexpr float kRetryIntervalSecs = 0.15f;
    // How long after the first press retries continue. Covers the acceleration seen in game logs
    // (up to ~500 ms) with margin.
    inline constexpr float kRetryWindowSecs = 1.5f;

    [[nodiscard]] constexpr bool IsMovementInput(float x, float y, bool autoMove) noexcept {
        return autoMove || (x * x + y * y) > kMoveDeadzone * kMoveDeadzone;
    }

    class SprintIntent {
    public:
        enum class Action { None, Press };

        // The hold was recognized and the caller sent its Down. When already moving, that Down is
        // the first attempt: retry it like a movement-start press if the game ignores it.
        void OnHoldStarted(bool moving, float nowSecs) noexcept {
            held = true;
            attempts = 0;
            if (moving) {
                StartAttempts(nowSecs);
            }
        }

        void OnReleased() noexcept {
            held = false;
            attempts = 0;
        }

        [[nodiscard]] bool IsHeld() const noexcept { return held; }

        // Presses sent in the current window (1 = the first one, edge or hold).
        [[nodiscard]] int PressAttempts() const noexcept { return attempts; }

        // Whether the sprint is still being attempted: held, pressed at least once and within the
        // retry window.
        [[nodiscard]] bool IsTrying(float nowSecs) const noexcept {
            return held && attempts > 0 && nowSecs - firstPressAt <= kRetryWindowSecs;
        }

        // Called once per frame, whether or not the action is held, to keep tracking movement.
        Action Update(bool paused, bool moving, bool sprinting, float nowSecs) noexcept {
            if (paused) {
                wasMoving = false;
                attempts = 0;
                return Action::None;
            }

            Action action = Action::None;
            if (!held || !moving || sprinting) {
                attempts = 0;
            } else if (!wasMoving) {
                StartAttempts(nowSecs);
                action = Action::Press;
            } else if (attempts > 0 && nowSecs - firstPressAt <= kRetryWindowSecs &&
                       nowSecs - lastPressAt >= kRetryIntervalSecs) {
                ++attempts;
                lastPressAt = nowSecs;
                action = Action::Press;
            }
            wasMoving = moving;
            return action;
        }

    private:
        void StartAttempts(float nowSecs) noexcept {
            attempts = 1;
            firstPressAt = nowSecs;
            lastPressAt = nowSecs;
        }

        bool held = false;
        bool wasMoving = false;
        int attempts = 0;
        float firstPressAt = 0.0f;
        float lastPressAt = 0.0f;
    };
}
