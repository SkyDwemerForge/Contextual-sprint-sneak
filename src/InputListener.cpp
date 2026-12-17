#include "InputListener.h"

#include <chrono>

#include "PCH.h"
#include "SSCState.h"

extern int g_SprintActionID;
extern int g_SneakActionID;

namespace {
    using Clock = std::chrono::steady_clock;

    float timeheld = 0.0f;
    bool g_sprintActive = false;

    float now() { return static_cast<float>(RE::GetDurationOfApplicationRunTime()) / 1000.0f; }

    // ButtonEvent::Create allocates from the game heap and the handlers never take ownership, so
    // creating one per call leaked an event each time. One event per user event is reused instead.
    RE::ButtonEvent* g_sneakEvent = nullptr;
    RE::ButtonEvent* g_sprintEvent = nullptr;

    RE::ButtonEvent* ReuseEvent(RE::ButtonEvent*& slot, const char* userEvent, float value, float heldDownSecs) {
        if (!slot) {
            slot = RE::ButtonEvent::Create(RE::INPUT_DEVICE::kKeyboard, userEvent, 0, value, heldDownSecs);
            return slot;
        }
        auto& data = slot->GetRuntimeData();
        data.value = value;
        data.heldDownSecs = heldDownSecs;
        return slot;
    }

    // --- Latency instrumentation ----------------------------------------------------------------
    // Measures, from the moment this mod asks a handler for a change, how long the player takes to
    // actually enter or leave sneak/sprint. Checked once per input poll (once per frame).

    constexpr auto kLatencyTimeout = std::chrono::milliseconds(2000);

    struct PendingChange {
        bool active = false;
        bool target = false;
        Clock::time_point requestedAt{};
    };

    PendingChange g_pendingSneak;
    PendingChange g_pendingSprint;
    bool g_stateKnown = false;
    bool g_lastSneaking = false;
    bool g_lastSprinting = false;

    RE::ActorState* GetPlayerState() {
        auto* player = RE::PlayerCharacter::GetSingleton();
        return player ? player->AsActorState() : nullptr;
    }

    void ExpectChange(PendingChange& pending, bool target) {
        pending.active = true;
        pending.target = target;
        pending.requestedAt = Clock::now();
    }

    double MillisecondsSince(Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }

    void ReportChange(const char* name, bool isOn, PendingChange& pending) {
        if (pending.active && pending.target == isOn) {
            SSC_DEBUG_LOG("[Latency] {} {} {:.0f} ms after the request", name, isOn ? "ON" : "OFF",
                          MillisecondsSince(pending.requestedAt));
            pending.active = false;
        } else {
            SSC_DEBUG_LOG("[Latency] {} {} (not requested by this mod)", name, isOn ? "ON" : "OFF");
        }
    }

    void ReportTimeout(const char* name, PendingChange& pending) {
        if (pending.active && Clock::now() - pending.requestedAt > kLatencyTimeout) {
            SSC_DEBUG_LOG("[Latency] {} {} requested but not reached after {} ms", name,
                          pending.target ? "ON" : "OFF", kLatencyTimeout.count());
            pending.active = false;
        }
    }

    void TrackPlayerState() {
        auto* state = GetPlayerState();
        if (!state) return;

        const bool sneaking = state->IsSneaking();
        const bool sprinting = state->IsSprinting();
        if (!g_stateKnown) {
            g_lastSneaking = sneaking;
            g_lastSprinting = sprinting;
            g_stateKnown = true;
            return;
        }

        if (sneaking != g_lastSneaking) {
            ReportChange("Sneak", sneaking, g_pendingSneak);
            g_lastSneaking = sneaking;
        }
        if (sprinting != g_lastSprinting) {
            ReportChange("Sprint", sprinting, g_pendingSprint);
            g_lastSprinting = sprinting;
        }
        ReportTimeout("Sneak", g_pendingSneak);
        ReportTimeout("Sprint", g_pendingSprint);
    }

    // --- Actions ----------------------------------------------------------------------------------

    void PerformSneakToggle() {
        auto* playerControls = RE::PlayerControls::GetSingleton();
        if (!playerControls) return;

        auto* sneakHandler = playerControls->sneakHandler;
        if (!sneakHandler) return;

        RE::ButtonEvent* fakeEvent = ReuseEvent(g_sneakEvent, "Sneak", 1.0f, 0.0f);
        if (!fakeEvent) return;

        if (auto* state = GetPlayerState()) {
            ExpectChange(g_pendingSneak, !state->IsSneaking());
        }

        SSC::BeginOwnedSneak();
        if (sneakHandler->CanProcess(fakeEvent)) {
            sneakHandler->ProcessButton(fakeEvent, &playerControls->data);
        }
        SSC::EndOwnedSneakNow();
    }

    void StartSprint() {
        auto* playerControls = RE::PlayerControls::GetSingleton();
        if (!playerControls) return;

        auto* sprintHandler = playerControls->sprintHandler;
        if (!sprintHandler) return;

        // Down: pressed this frame (value > 0, heldDownSecs == 0).
        RE::ButtonEvent* fakeEvent = ReuseEvent(g_sprintEvent, "Sprint", 1.0f, 0.0f);
        if (!fakeEvent) return;

        ExpectChange(g_pendingSprint, true);
        g_sprintActive = true;
        SSC::BeginOwnedSprint();
        if (sprintHandler->CanProcess(fakeEvent)) {
            sprintHandler->ProcessButton(fakeEvent, &playerControls->data);
        }
        timeheld = now();
        SSC_DEBUG_LOG("[SSC] Sprint started");
    }

    void StopSprint() {
        auto* playerControls = RE::PlayerControls::GetSingleton();
        if (!playerControls) return;

        auto* sprintHandler = playerControls->sprintHandler;
        if (!sprintHandler) return;

        // Up: released (value == 0, heldDownSecs > 0).
        const float held = std::max(now() - timeheld, 0.001f);
        RE::ButtonEvent* fakeEvent = ReuseEvent(g_sprintEvent, "Sprint", 0.0f, held);
        if (!fakeEvent) return;

        if (auto* state = GetPlayerState(); state && state->IsSprinting()) {
            ExpectChange(g_pendingSprint, false);
        } else {
            g_pendingSprint.active = false;
        }

        SSC::BeginOwnedSprint();
        if (sprintHandler->CanProcess(fakeEvent)) {
            sprintHandler->ProcessButton(fakeEvent, &playerControls->data);
        }
        SSC::EndOwnedSprintNow();
        g_sprintActive = false;
        timeheld = 0.0f;
        SSC_DEBUG_LOG("[SSC] Sprint stopped after {:.2f} s", held);
    }

    // Held: still pressed (value > 0, heldDownSecs growing), sent every frame between Down and Up,
    // as a real key would. Without it the handler only ever saw the Down and the Up.
    void SendSprintHeld() {
        if (!g_sprintActive) return;

        if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) return;

        auto* playerControls = RE::PlayerControls::GetSingleton();
        if (!playerControls) return;

        auto* sprintHandler = playerControls->sprintHandler;
        if (!sprintHandler) return;

        const float held = std::max(now() - timeheld, 0.001f);
        RE::ButtonEvent* fakeEvent = ReuseEvent(g_sprintEvent, "Sprint", 1.0f, held);
        if (!fakeEvent) return;

        if (sprintHandler->CanProcess(fakeEvent)) {
            sprintHandler->ProcessButton(fakeEvent, &playerControls->data);
        }
    }
}

RE::BSEventNotifyControl InputListener::InputListener::ProcessEvent(const SKSE::ModCallbackEvent* a_event,
                                                                    RE::BSTEventSource<SKSE::ModCallbackEvent>*) {
    if (!a_event) return RE::BSEventNotifyControl::kContinue;

    std::string_view eventName = a_event->eventName.c_str();
    auto inputID = static_cast<int>(a_event->numArg);
    if (eventName == "InputManager_ActionTriggered") {
        if (inputID == g_SneakActionID) {
            SSC_DEBUG_LOG("[SSC] Tap → Sneak");
            PerformSneakToggle();
        }
        if (inputID == g_SprintActionID) {
            SSC_DEBUG_LOG("[SSC] Hold → Sprint");
            StartSprint();
        }
    } else if (eventName == "InputManager_ActionReleased" && inputID == g_SprintActionID) {
        SSC_DEBUG_LOG("[SSC] Release → Stop Sprint");
        StopSprint();
    }

    return RE::BSEventNotifyControl::kContinue;
}

// Called from the input poll hook, once per frame, before the frame's input events are dispatched.
void InputListener::UpdateSSC() {
    TrackPlayerState();
    SendSprintHeld();
}
