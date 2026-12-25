// Unit tests for SSC::SprintIntent. Built only with -DSSC_BUILD_TESTS=ON; no game needed.

#include "SprintIntent.h"

#include <cstdio>
#include <cstdlib>

namespace {
    int g_failures = 0;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);   \
            ++g_failures;                                                          \
        }                                                                          \
    } while (false)

    using Action = SSC::SprintIntent::Action;

    // One frame at 30 FPS, as in the logs.
    constexpr float kFrame = 1.0f / 30.0f;

    void TestIsMovementInput() {
        CHECK(!SSC::IsMovementInput(0.0f, 0.0f, false));
        CHECK(!SSC::IsMovementInput(0.03f, 0.03f, false));  // inside the deadzone
        CHECK(SSC::IsMovementInput(0.0f, 1.0f, false));
        CHECK(SSC::IsMovementInput(0.0f, 0.0f, true));
    }

    // US1: hold recognized while standing, then start moving -> Press on the edge, none once sprinting.
    void TestHeldThenMove() {
        SSC::SprintIntent s;
        s.OnHoldStarted(false, 0.0f);
        float t = 0.0f;
        for (int i = 0; i < 3; ++i, t += kFrame) {
            CHECK(s.Update(false, false, false, t) == Action::None);
        }
        CHECK(s.Update(false, true, false, t) == Action::Press);
        CHECK(s.PressAttempts() == 1);
        t += kFrame;
        CHECK(s.Update(false, true, false, t) == Action::None);  // too soon to retry
        t += kFrame;
        CHECK(s.Update(false, true, true, t) == Action::None);   // sprinting: done
        CHECK(s.PressAttempts() == 0);
        t += 1.0f;
        CHECK(s.Update(false, true, true, t) == Action::None);
    }

    // US1: the game has not started sprinting -> retries within the window, then it stops trying.
    void TestRetriesAreBounded() {
        SSC::SprintIntent s;
        s.OnHoldStarted(false, 0.0f);
        CHECK(s.Update(false, false, false, 0.0f) == Action::None);

        int presses = 0;
        float lastPress = 0.0f;
        for (float t = 0.1f; t < 5.0f; t += kFrame) {
            if (s.Update(false, true, false, t) == Action::Press) {
                ++presses;
                lastPress = t;
            }
        }
        const int maxPresses = 1 + static_cast<int>(SSC::kRetryWindowSecs / SSC::kRetryIntervalSecs);
        CHECK(presses >= 4);  // the logs needed up to the 4th press (~500 ms)
        CHECK(presses <= maxPresses);
        CHECK(lastPress <= 0.1f + SSC::kRetryWindowSecs);

        // A new movement start is a new edge, with its own window.
        CHECK(s.Update(false, false, false, 5.0f) == Action::None);
        CHECK(s.Update(false, true, false, 5.1f) == Action::Press);
    }

    // Retries are spaced: never two presses closer than kRetryIntervalSecs.
    void TestRetriesAreSpaced() {
        SSC::SprintIntent s;
        s.OnHoldStarted(false, 0.0f);
        CHECK(s.Update(false, false, false, 0.0f) == Action::None);
        CHECK(s.Update(false, true, false, 1.0f) == Action::Press);
        CHECK(s.Update(false, true, false, 1.0f + SSC::kRetryIntervalSecs - 0.01f) == Action::None);
        CHECK(s.Update(false, true, false, 1.0f + SSC::kRetryIntervalSecs + 0.001f) == Action::Press);
        CHECK(s.PressAttempts() == 2);
    }

    // FR-006: once sprinting, losing the sprint while still moving (no stamina) is not fought.
    void TestNoRetryAfterSprintEnds() {
        SSC::SprintIntent s;
        s.OnHoldStarted(false, 0.0f);
        CHECK(s.Update(false, false, false, 0.0f) == Action::None);
        CHECK(s.Update(false, true, false, 0.1f) == Action::Press);
        CHECK(s.Update(false, true, true, 0.2f) == Action::None);
        for (float t = 0.3f; t < 2.0f; t += kFrame) {
            CHECK(s.Update(false, true, false, t) == Action::None);
        }
    }

    // US1 / FR-004: released before moving -> no Press.
    void TestReleasedBeforeMove() {
        SSC::SprintIntent s;
        s.OnHoldStarted(false, 0.0f);
        CHECK(s.Update(false, false, false, 0.0f) == Action::None);
        s.OnReleased();
        CHECK(s.Update(false, true, false, 0.1f) == Action::None);
    }

    // FR-004: released between retries -> no more presses.
    void TestReleasedDuringRetries() {
        SSC::SprintIntent s;
        s.OnHoldStarted(false, 0.0f);
        CHECK(s.Update(false, false, false, 0.0f) == Action::None);
        CHECK(s.Update(false, true, false, 0.1f) == Action::Press);
        s.OnReleased();
        for (float t = 0.2f; t < 1.0f; t += kFrame) {
            CHECK(s.Update(false, true, false, t) == Action::None);
        }
    }

    void TestNeverHeld() {
        SSC::SprintIntent s;
        CHECK(s.Update(false, true, false, 0.0f) == Action::None);
    }

    // US2 / SC-003: stop and walk again 5 times in the same hold -> 5 edge presses.
    void TestStopAndResumeCycles() {
        SSC::SprintIntent s;
        s.OnHoldStarted(false, 0.0f);
        int presses = 0;
        float t = 0.0f;
        for (int i = 0; i < 5; ++i) {
            const Action start = s.Update(false, true, false, t);
            CHECK(start == Action::Press);
            presses += start == Action::Press ? 1 : 0;
            t += kFrame;
            CHECK(s.Update(false, true, true, t) == Action::None);
            t += kFrame;
            CHECK(s.Update(false, false, false, t) == Action::None);
            t += 1.0f;
        }
        CHECK(presses == 5);
    }

    // US2 / FR-007: a pause sends nothing and resets the edge; a release during the pause wins.
    void TestPauseResetsMovementEdge() {
        SSC::SprintIntent s;
        s.OnHoldStarted(false, 0.0f);
        CHECK(s.Update(false, true, true, 0.0f) == Action::None);
        CHECK(s.Update(true, true, false, 0.1f) == Action::None);   // paused: nothing is sent
        CHECK(s.Update(false, true, false, 5.0f) == Action::Press);  // first moving frame after the menu

        s.OnReleased();
        CHECK(s.Update(true, true, false, 5.1f) == Action::None);
        CHECK(s.Update(false, true, false, 6.0f) == Action::None);
    }

    // US3 / FR-008: a hold recognized while already moving, with the game sprinting on that first
    // Down (~66 ms later), adds no extra press.
    void TestHoldStartedWhileMoving() {
        SSC::SprintIntent s;
        CHECK(s.Update(false, true, false, 0.0f) == Action::None);
        s.OnHoldStarted(true, 0.0f);
        float t = kFrame;
        CHECK(s.Update(false, true, false, t) == Action::None);
        t += kFrame;
        for (; t < 2.0f; t += kFrame) {
            CHECK(s.Update(false, true, true, t) == Action::None);
        }
    }

    // US1: hold recognized while still accelerating (started walking right when pressing) -> the
    // ignored first Down is retried until the game sprints.
    void TestHoldStartedWhileAccelerating() {
        SSC::SprintIntent s;
        CHECK(s.Update(false, true, false, 0.0f) == Action::None);
        s.OnHoldStarted(true, 0.2f);
        CHECK(s.PressAttempts() == 1);
        CHECK(s.Update(false, true, false, 0.2f + kFrame) == Action::None);
        CHECK(s.Update(false, true, false, 0.2f + SSC::kRetryIntervalSecs + 0.001f) == Action::Press);
        CHECK(s.PressAttempts() == 2);
        CHECK(s.Update(false, true, true, 0.5f) == Action::None);
        CHECK(s.PressAttempts() == 0);
    }

    void TestIsTrying() {
        SSC::SprintIntent s;
        CHECK(!s.IsTrying(0.0f));
        s.OnHoldStarted(false, 0.0f);
        CHECK(!s.IsTrying(0.0f));  // standing still: nothing was attempted yet
        CHECK(s.Update(false, false, false, 0.0f) == Action::None);
        CHECK(s.Update(false, true, false, 1.0f) == Action::Press);
        CHECK(s.IsTrying(1.0f));
        CHECK(s.IsTrying(1.0f + SSC::kRetryWindowSecs - 0.01f));
        CHECK(!s.IsTrying(1.0f + SSC::kRetryWindowSecs + 0.01f));
        CHECK(s.Update(false, true, true, 1.1f) == Action::None);
        CHECK(!s.IsTrying(1.1f));  // sprinting

        s.OnHoldStarted(true, 2.0f);
        CHECK(s.IsTrying(2.0f));
        s.OnReleased();
        CHECK(!s.IsTrying(2.0f));
    }
}

int main() {
    TestIsMovementInput();
    TestHeldThenMove();
    TestRetriesAreBounded();
    TestRetriesAreSpaced();
    TestNoRetryAfterSprintEnds();
    TestReleasedBeforeMove();
    TestReleasedDuringRetries();
    TestNeverHeld();
    TestStopAndResumeCycles();
    TestPauseResetsMovementEdge();
    TestHoldStartedWhileMoving();
    TestHoldStartedWhileAccelerating();
    TestIsTrying();

    if (g_failures == 0) {
        std::printf("all SprintIntent tests passed\n");
        return EXIT_SUCCESS;
    }
    std::printf("%d SprintIntent check(s) failed\n", g_failures);
    return EXIT_FAILURE;
}
