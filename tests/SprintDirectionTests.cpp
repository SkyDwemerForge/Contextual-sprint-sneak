// Unit tests for SSC::SprintDirection. Built only with -DSSC_BUILD_TESTS=ON; no game needed.

#include "SprintDirection.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace {
    int g_failures = 0;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);   \
            ++g_failures;                                                          \
        }                                                                          \
    } while (false)

    using SSC::DirectionInput;
    using SSC::SprintDirection;
    using Phase = SSC::SprintDirection::Phase;

    constexpr float kFrame = 1.0f / 60.0f;

    // Running backwards, sprint on, in vanilla style.
    DirectionInput Backwards(float now) {
        DirectionInput in;
        in.rawX = 0.0f;
        in.rawY = -1.0f;
        in.vanillaStyle = true;
        in.sprintWanted = true;
        in.sprinting = true;
        in.now = now;
        return in;
    }

    // A machine already in Running. The next frame is at `now`.
    SprintDirection InRunning(float& now) {
        SprintDirection s;
        for (int i = 0; i < SSC::kVanillaFramesToStart; ++i, now += kFrame) {
            s.Update(Backwards(now));
        }
        CHECK(s.GetPhase() == Phase::Running);
        return s;
    }

    SprintDirection InAttack(float& now) {
        auto s = InRunning(now);
        auto in = Backwards(now);
        in.attackState = 1;
        CHECK(s.Update(in) == Phase::Attack);
        now += kFrame;
        return s;
    }

    void TestFrontalRange() {
        const float d = std::sqrt(0.5f);
        CHECK(SSC::IsFrontal(0.0f, 1.0f));
        CHECK(SSC::IsFrontal(d, d));
        CHECK(SSC::IsFrontal(-d, d));
        CHECK(!SSC::IsFrontal(1.0f, 0.0f));
        CHECK(!SSC::IsFrontal(-1.0f, 0.0f));
        CHECK(!SSC::IsFrontal(d, -d));
        CHECK(!SSC::IsFrontal(-d, -d));
        CHECK(!SSC::IsFrontal(0.0f, -1.0f));

        for (const float x : {0.74f, -0.74f}) CHECK(SSC::IsFrontal(x, std::sqrt(1.0f - x * x)));
        for (const float x : {0.76f, -0.76f}) CHECK(!SSC::IsFrontal(x, std::sqrt(1.0f - x * x)));

        // The range is an angle: how far the stick is pushed does not matter.
        CHECK(SSC::IsFrontal(0.05f, 0.1f));
        CHECK(!SSC::IsFrontal(0.1f, 0.01f));
        CHECK(!SSC::IsFrontal(0.0f, 0.0f));
        CHECK(SSC::IsFrontal(SSC::kForwardX, SSC::kForwardY));
    }

    void TestIdleToRunning() {
        float now = 0.0f;
        InRunning(now);

        // Each missing condition keeps it idle.
        const auto staysIdle = [](auto&& change) {
            SprintDirection s;
            for (int i = 0; i < 10; ++i) {
                auto in = Backwards(static_cast<float>(i) * kFrame);
                change(in);
                if (s.Update(in) != Phase::Idle) return false;
            }
            return true;
        };
        CHECK(!staysIdle([](DirectionInput&) {}));
        CHECK(staysIdle([](DirectionInput& in) { in.sprintWanted = in.sprinting = false; }));
        CHECK(staysIdle([](DirectionInput& in) { in.vanillaStyle = false; }));
        CHECK(staysIdle([](DirectionInput& in) { in.blocked = true; }));
        CHECK(staysIdle([](DirectionInput& in) { in.paused = true; }));
        CHECK(staysIdle([](DirectionInput& in) { in.rawY = 1.0f; }));
        CHECK(staysIdle([](DirectionInput& in) { in.rawY = 0.0f; }));
        // Trying to start, not sprinting yet, is enough.
        CHECK(!staysIdle([](DirectionInput& in) { in.sprinting = false; }));
    }

    // The directional mode reports vanilla style for a moment after blocking, aiming or casting.
    void TestVanillaFrames() {
        SprintDirection s;
        float now = 0.0f;
        const auto frame = [&](bool vanilla) {
            auto in = Backwards(now += kFrame);
            in.vanillaStyle = vanilla;
            return s.Update(in);
        };
        for (int i = 1; i < SSC::kVanillaFramesToStart; ++i) CHECK(frame(true) == Phase::Idle);
        CHECK(frame(false) == Phase::Idle);
        for (int i = 1; i < SSC::kVanillaFramesToStart; ++i) CHECK(frame(true) == Phase::Idle);
        CHECK(frame(true) == Phase::Running);

        // Counted before the sprint too, so a player who is already moving does not wait.
        SprintDirection walking;
        for (int i = 0; i < SSC::kVanillaFramesToStart; ++i) {
            auto in = Backwards(now += kFrame);
            in.sprintWanted = in.sprinting = false;
            CHECK(walking.Update(in) == Phase::Idle);
        }
        CHECK(walking.Update(Backwards(now += kFrame)) == Phase::Running);
    }

    void TestRunningToIdle() {
        const auto after = [](auto&& change) {
            float now = 0.0f;
            auto s = InRunning(now);
            auto in = Backwards(now);
            change(in);
            return s.Update(in);
        };
        CHECK(after([](DirectionInput&) {}) == Phase::Running);
        CHECK(after([](DirectionInput& in) { in.rawY = 1.0f; }) == Phase::Idle);
        CHECK(after([](DirectionInput& in) { in.rawY = 0.0f; }) == Phase::Idle);
        CHECK(after([](DirectionInput& in) { in.sprintWanted = in.sprinting = false; }) == Phase::Idle);
        CHECK(after([](DirectionInput& in) { in.vanillaStyle = false; }) == Phase::Idle);
        CHECK(after([](DirectionInput& in) { in.blocked = true; }) == Phase::Idle);
        CHECK(after([](DirectionInput& in) { in.paused = true; }) == Phase::Idle);
        // The direction can change without leaving Running.
        CHECK(after([](DirectionInput& in) { in.rawX = 1.0f, in.rawY = 0.0f; }) == Phase::Running);
    }

    void TestRunningToAttack() {
        const auto after = [](auto&& change) {
            float now = 0.0f;
            auto s = InRunning(now);
            auto in = Backwards(now);
            in.attackState = 1;
            change(in);
            return s.Update(in);
        };
        CHECK(after([](DirectionInput&) {}) == Phase::Attack);
        // The attack starts and the sprint ends in the same frame.
        CHECK(after([](DirectionInput& in) { in.sprintWanted = in.sprinting = false; }) == Phase::Attack);
        CHECK(after([](DirectionInput& in) { in.rawY = 0.0f; }) == Phase::Attack);
        CHECK(after([](DirectionInput& in) { in.blocked = true; }) == Phase::Idle);
        CHECK(after([](DirectionInput& in) { in.paused = true; }) == Phase::Idle);
        // Bash (6) and bow (8 and up) are not melee attacks.
        CHECK(after([](DirectionInput& in) { in.attackState = 6; }) == Phase::Running);
        CHECK(after([](DirectionInput& in) { in.attackState = 8; }) == Phase::Running);

        // An attack that did not start from Running changes nothing.
        SprintDirection s;
        auto in = Backwards(0.0f);
        in.rawY = 1.0f;
        in.attackState = 1;
        for (int i = 0; i < 5; ++i) CHECK(s.Update(in) == Phase::Idle);
        in.rawY = -1.0f;
        CHECK(s.Update(in) == Phase::Idle);
    }

    void TestAttackEnds() {
        // 1 -> 2 -> 3 -> 0: the attack is over.
        {
            float now = 0.0f;
            auto s = InAttack(now);
            for (const std::uint32_t state : {1u, 2u, 3u, 0u}) {
                auto in = Backwards(now += 0.2f);
                in.sprintWanted = in.sprinting = false;
                in.attackState = state;
                CHECK(s.Update(in) == (state ? Phase::Attack : Phase::Idle));
            }
        }
        // 1 -> 2 -> 3 -> 1: another attack, which does not keep the direction nor bring Attack back.
        {
            float now = 0.0f;
            auto s = InAttack(now);
            const auto step = [&](std::uint32_t state) {
                auto in = Backwards(now += 0.2f);
                in.sprintWanted = in.sprinting = false;
                in.attackState = state;
                return s.Update(in);
            };
            for (const std::uint32_t state : {2u, 3u}) CHECK(step(state) == Phase::Attack);
            for (const std::uint32_t state : {1u, 2u, 3u, 0u}) CHECK(step(state) == Phase::Idle);
        }
        // Interrupted.
        for (int which = 0; which < 2; ++which) {
            float now = 0.0f;
            auto s = InAttack(now);
            auto in = Backwards(now);
            in.attackState = 2;
            (which ? in.paused : in.blocked) = true;
            CHECK(s.Update(in) == Phase::Idle);
        }
        // Stuck: the limit lets go.
        {
            float now = 0.0f;
            auto s = InAttack(now);
            const float start = now;
            auto in = Backwards(now);
            in.sprintWanted = in.sprinting = false;
            in.attackState = 2;
            for (; now - start < 2.9f; now += kFrame) {
                in.now = now;
                CHECK(s.Update(in) == Phase::Attack);
            }
            in.now = start + 3.1f;
            CHECK(s.Update(in) == Phase::Idle);
            in.now += kFrame;
            CHECK(s.Update(in) == Phase::Idle);
        }
    }

    // The fake direction goes on while the sprint lasts, so an attack does not cut it short.
    void TestNeedsForward() {
        float now = 0.0f;
        SprintDirection idle;
        CHECK(!idle.NeedsForward());
        CHECK(InRunning(now).NeedsForward());

        auto s = InAttack(now);
        CHECK(s.NeedsForward());
        auto in = Backwards(now);
        in.attackState = 1;
        in.rawY = 0.0f;  // stopped: the sprint must be able to end
        s.Update(in);
        CHECK(!s.NeedsForward());
        in = Backwards(now += kFrame);
        in.attackState = 2;
        in.sprintWanted = in.sprinting = false;
        CHECK(s.Update(in) == Phase::Attack);
        CHECK(!s.NeedsForward());
    }

    // Walking backwards is too slow for the game to call it running, so the start is helped.
    void TestCountsAsRunning() {
        float now = 0.0f;
        auto s = InRunning(now);
        CHECK(!s.CountsAsRunning());  // already sprinting

        const auto trying = [&](float x, float y) {
            auto in = Backwards(now += kFrame);
            in.sprinting = false;
            in.rawX = x;
            in.rawY = y;
            s.Update(in);
            return s.CountsAsRunning();
        };
        CHECK(trying(0.0f, -1.0f));
        CHECK(trying(0.0f, -0.88f));
        CHECK(trying(-0.7f, -0.7f));
        CHECK(!trying(0.0f, -0.5f));  // walking
        CHECK(!trying(0.0f, 1.0f));   // forward: the game's own rule
        CHECK(!trying(0.0f, 0.0f));

        CHECK(trying(0.0f, -1.0f));
        auto in = Backwards(now += kFrame);
        in.sprinting = false;
        in.attackState = 1;
        CHECK(s.Update(in) == Phase::Attack);
        CHECK(!s.CountsAsRunning());

        s = InRunning(now);
        CHECK(trying(0.0f, -1.0f));
        s.Reset();
        CHECK(!s.CountsAsRunning());
    }

    void TestLastRaw() {
        float now = 0.0f;
        auto s = InRunning(now);
        // Reading back the fake direction means there was no new input this frame.
        auto in = Backwards(now);
        in.rawX = SSC::kForwardX;
        in.rawY = SSC::kForwardY;
        CHECK(s.Update(in) == Phase::Running);
        CHECK(s.RawX() == 0.0f && s.RawY() == -1.0f);

        in = Backwards(now += kFrame);
        in.rawX = 1.0f;
        in.rawY = 0.0f;
        s.Update(in);
        CHECK(s.RawX() == 1.0f && s.RawY() == 0.0f);

        in.rawX = 0.0f;
        CHECK(s.Update(in) == Phase::Idle);
        CHECK(s.RawX() == 0.0f && s.RawY() == 0.0f);

        // With nothing remembered, the fake direction says nothing about the player.
        in.rawX = SSC::kForwardX;
        in.rawY = SSC::kForwardY;
        CHECK(s.Update(in) == Phase::Idle);
        CHECK(s.RawX() == 0.0f && s.RawY() == 0.0f);
    }

    void TestReset() {
        float now = 0.0f;
        for (auto s : {InRunning(now), InAttack(now)}) {
            s.Reset();
            CHECK(s.GetPhase() == Phase::Idle);
            CHECK(!s.NeedsForward());
            CHECK(s.RawX() == 0.0f && s.RawY() == 0.0f);
            CHECK(s.Update(Backwards(now)) == Phase::Idle);  // the frame count starts over
        }
        auto s = InRunning(now);
        auto in = Backwards(now);
        in.paused = true;
        s.Update(in);
        CHECK(s.RawX() == 0.0f && s.RawY() == 0.0f);
    }
}

int main() {
    TestFrontalRange();
    TestIdleToRunning();
    TestVanillaFrames();
    TestRunningToIdle();
    TestRunningToAttack();
    TestAttackEnds();
    TestNeedsForward();
    TestCountsAsRunning();
    TestLastRaw();
    TestReset();

    if (g_failures == 0) {
        std::printf("all SprintDirection tests passed\n");
        return EXIT_SUCCESS;
    }
    std::printf("%d SprintDirection check(s) failed\n", g_failures);
    return EXIT_FAILURE;
}
