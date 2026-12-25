#pragma once

// Decides when the sprint needs help to run in the direction the player asked for.
//
// In the vanilla style of True Directional Movement (TDM), the character faces the camera and the
// sprint is only accepted with the stick pushed forward, although TDM already knows how to turn the
// character and run anywhere. While a sprint points outside that range, the caller shows TDM's check
// a forward direction (see DirectionalSprint.h). During an attack started in that sprint, the caller
// also keeps the character from turning back to the camera until the blow is over.
//
// Rules in specs/003-sprint-any-direction/data-model.md.
//
// Standard library only: no RE/ or SKSE/ includes, so it can be unit tested without the game.

#include <cmath>
#include <cstdint>

namespace SSC {
    // The direction shown to the check. The unusual length tells it apart from a real input when it
    // is read back.
    inline constexpr float kForwardX = 0.0f;
    inline constexpr float kForwardY = 0.9990234f;

    // The limit TDM uses for the sideways part of the normalized direction.
    inline constexpr float kMaxSideways = 0.75f;

    // The sprint only starts if the player is already running, and the game decides that by comparing
    // the current speed with the forward running speed. Walking backwards never gets there, so in a
    // directed start the stick is checked instead. Forward, this is about how far it has to be pushed.
    inline constexpr float kMinRunInput = 0.87f;

    // In its directional mode, TDM also reports vanilla style for a moment after blocking, aiming or
    // casting. Nothing starts until the style has lasted this many frames.
    inline constexpr int kVanillaFramesToStart = 3;

    // An attack never holds the direction for longer than this.
    inline constexpr float kMaxAttackSecs = 3.0f;

    // Whether the game would accept a sprint in this direction by itself.
    [[nodiscard]] inline bool IsFrontal(float x, float y) noexcept {
        const float length = std::sqrt(x * x + y * y);
        return length > 0.0f && y > 0.0f && std::fabs(x) < kMaxSideways * length;
    }

    // What the game reports in one frame, read after the frame's input was processed.
    struct DirectionInput {
        float rawX = 0.0f;  // direction asked by the player, or the fake one if there was no new input
        float rawY = 0.0f;
        bool vanillaStyle = false;
        bool sprintWanted = false;  // sprinting, or trying to
        bool sprinting = false;
        std::uint32_t attackState = 0;  // RE::ATTACK_STATE_ENUM
        bool blocked = false;           // any situation in which the feature must not act
        bool paused = false;
        float now = 0.0f;  // seconds
    };

    class SprintDirection {
    public:
        enum class Phase { Idle, Running, Attack };

        // Called once per frame.
        Phase Update(const DirectionInput& in) noexcept {
            vanillaFrames = !in.vanillaStyle                         ? 0
                            : vanillaFrames < kVanillaFramesToStart ? vanillaFrames + 1
                                                                     : vanillaFrames;
            if (in.paused) {
                rawX = rawY = 0.0f;
            } else if (in.rawX != kForwardX || in.rawY != kForwardY) {
                rawX = in.rawX;
                rawY = in.rawY;
            }

            phase = Next(in);
            const bool pointsAway = (rawX != 0.0f || rawY != 0.0f) && !IsFrontal(rawX, rawY);
            // During an attack the game ends the sprint by itself shortly after. Until then the check
            // still has to pass, or the attack would cut the sprint short.
            needsForward = phase == Phase::Running || (phase == Phase::Attack && in.sprinting && pointsAway);
            const bool pushed = rawX * rawX + rawY * rawY >= kMinRunInput * kMinRunInput;
            countsAsRunning = phase == Phase::Running && !in.sprinting && pushed;
            attackState = in.attackState;
            return phase;
        }

        void Reset() noexcept { *this = {}; }

        [[nodiscard]] Phase GetPhase() const noexcept { return phase; }
        [[nodiscard]] bool NeedsForward() const noexcept { return needsForward; }

        // Whether the player should count as running although the speed says otherwise. Only until
        // the sprint starts.
        [[nodiscard]] bool CountsAsRunning() const noexcept { return countsAsRunning; }

        // The last direction the player really asked for.
        [[nodiscard]] float RawX() const noexcept { return rawX; }
        [[nodiscard]] float RawY() const noexcept { return rawY; }

    private:
        // kDraw to kFollowThrough. Bash and bows are not included.
        static constexpr bool IsAttacking(std::uint32_t state) noexcept { return state >= 1 && state <= 5; }

        // The order matters: an attack and the end of the sprint may come in the same frame.
        [[nodiscard]] Phase Next(const DirectionInput& in) noexcept {
            if (in.paused || in.blocked) return Phase::Idle;

            const bool attacking = IsAttacking(in.attackState);
            if (phase == Phase::Attack) {
                // In a combo the state goes back to 1 without passing through 0.
                const bool anotherAttack = in.attackState == 1 && attackState > 1;
                const bool over = !attacking || anotherAttack || in.now - attackSince > kMaxAttackSecs;
                return over ? Phase::Idle : Phase::Attack;
            }
            if (attacking) {
                if (phase != Phase::Running) return Phase::Idle;
                attackSince = in.now;
                return Phase::Attack;
            }

            const bool moving = rawX != 0.0f || rawY != 0.0f;
            const bool enoughFrames = phase == Phase::Running || vanillaFrames >= kVanillaFramesToStart;
            const bool run = in.vanillaStyle && enoughFrames && in.sprintWanted && moving && !IsFrontal(rawX, rawY);
            return run ? Phase::Running : Phase::Idle;
        }

        Phase phase = Phase::Idle;
        bool needsForward = false;
        bool countsAsRunning = false;
        float rawX = 0.0f;
        float rawY = 0.0f;
        int vanillaFrames = 0;
        std::uint32_t attackState = 0;
        float attackSince = 0.0f;
    };
}
