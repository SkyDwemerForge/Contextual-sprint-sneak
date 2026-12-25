#include "InputListener.h"

#include <chrono>

#include "Diagnostics.h"
#include "PCH.h"
#include "SSCState.h"
#include "SprintIntent.h"

extern int g_SprintActionID;
extern int g_SneakActionID;

namespace {
    using Clock = std::chrono::steady_clock;

    float timeheld = 0.0f;
    // Whether the Sprint action is held, and when to re-press it on the movement-start edge.
    SSC::SprintIntent g_sprintIntent;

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
        // What the latency is measured from, as printed in the log ("the request", "movement start").
        const char* origin = "the request";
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

    // Whether the actor that actually runs is sprinting: the horse when mounted, the player otherwise.
    bool IsSprintingNow() {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return false;

        if (player->IsOnMount()) {
            RE::NiPointer<RE::Actor> mount;
            if (player->GetMount(mount) && mount) {
                return mount->AsActorState()->IsSprinting();
            }
        }
        return player->AsActorState()->IsSprinting();
    }

    bool IsPlayerMovingNow() {
        auto* playerControls = RE::PlayerControls::GetSingleton();
        if (!playerControls) return false;

        const auto& data = playerControls->data;
        return SSC::IsMovementInput(data.moveInputVec.x, data.moveInputVec.y, data.autoMove);
    }

    void ExpectChange(PendingChange& pending, bool target, const char* origin = "the request") {
        pending.active = true;
        pending.target = target;
        pending.requestedAt = Clock::now();
        pending.origin = origin;
    }

    double MillisecondsSince(Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }

    void ReportChange(const char* name, bool isOn, PendingChange& pending) {
        if (pending.active && pending.target == isOn) {
            SSC_DEBUG_LOG("[Latency] {} {} {:.0f} ms after {}", name, isOn ? "ON" : "OFF",
                          MillisecondsSince(pending.requestedAt), pending.origin);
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
        const bool sprinting = IsSprintingNow();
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

    RE::SprintHandler* GetSprintHandler() {
        auto* playerControls = RE::PlayerControls::GetSingleton();
        return playerControls ? playerControls->sprintHandler : nullptr;
    }

    // Sends one Sprint button event to the game's SprintHandler as this mod's input. The caller sets
    // the mod's ownership first. Returns whether the handler accepted the event.
    bool SendSprintButton(float value, float heldDownSecs) {
        auto* playerControls = RE::PlayerControls::GetSingleton();
        if (!playerControls || !playerControls->sprintHandler) return false;

        RE::ButtonEvent* event = ReuseEvent(g_sprintEvent, "Sprint", value, heldDownSecs);
        if (!event || !playerControls->sprintHandler->CanProcess(event)) return false;

        playerControls->sprintHandler->ProcessButton(event, &playerControls->data);
        return true;
    }

    float HeldSeconds() { return std::max(now() - timeheld, 0.001f); }

    void StartSprint() {
        if (!GetSprintHandler()) return;

        // Standing still the game cannot sprint yet, so nothing is expected: RePressSprint registers
        // the expectation when movement starts. Expecting it here would time out after 2 s.
        const bool moving = IsPlayerMovingNow();
        if (moving) {
            ExpectChange(g_pendingSprint, true);
        }
        g_sprintIntent.OnHoldStarted(moving, now());
        SSC::BeginOwnedSprint();

        // Down: pressed this frame (value > 0, heldDownSecs == 0).
        const bool accepted = SendSprintButton(1.0f, 0.0f);
        timeheld = now();
        SSC_DEBUG_LOG("[SSC] Sprint started ({}, accepted {})", moving ? "moving" : "standing still", accepted);
    }

    void StopSprint() {
        if (!GetSprintHandler()) return;

        if (IsSprintingNow()) {
            ExpectChange(g_pendingSprint, false);
        } else {
            g_pendingSprint.active = false;
        }

        // Up: released (value == 0, heldDownSecs > 0).
        const float held = HeldSeconds();
        SSC::BeginOwnedSprint();
        const bool accepted = SendSprintButton(0.0f, held);
        SSC::EndOwnedSprintNow();
        g_sprintIntent.OnReleased();
        timeheld = 0.0f;
        SSC_DEBUG_LOG("[SSC] Sprint stopped after {:.2f} s (accepted {})", held, accepted);
    }

    // Presses Sprint again while it is held and the player moves without sprinting. The game ignores
    // a press while the player is standing still or still accelerating, so the first press after
    // movement starts (or after a hold recognized mid-acceleration) is usually lost; SprintIntent
    // repeats it a few times until the game starts sprinting.
    void RePressSprint(int attempt) {
        if (!GetSprintHandler()) return;

        // Attempt 1 here is the movement-start edge. Retries after a hold recognized while moving
        // keep the expectation StartSprint registered, measured from the request.
        if (attempt == 1) {
            ExpectChange(g_pendingSprint, true, "movement start");
        }
        SSC::BeginOwnedSprint();
        const bool accepted = SendSprintButton(1.0f, 0.0f);
        // The Held events that follow count from this Down, as after a real key press.
        timeheld = now();
        if (attempt == 1) {
            SSC_DEBUG_LOG("[SSC] Sprint re-pressed on movement start (accepted {})", accepted);
        } else {
            SSC_DEBUG_LOG("[SSC] Sprint re-pressed, attempt {} (accepted {})", attempt, accepted);
        }
    }

    // Held: still pressed (value > 0, heldDownSecs growing), sent every frame between Down and Up,
    // as a real key would. Without it the handler only ever saw the Down and the Up.
    void SendSprintHeld() {
        if (!g_sprintIntent.IsHeld()) return;

        if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) return;

        SendSprintButton(1.0f, HeldSeconds());
    }
}

RE::BSEventNotifyControl InputListener::InputListener::ProcessEvent(const SKSE::ModCallbackEvent* a_event,
                                                                    RE::BSTEventSource<SKSE::ModCallbackEvent>*) {
    if (!a_event) return RE::BSEventNotifyControl::kContinue;

    std::string_view eventName = a_event->eventName.c_str();
    auto inputID = static_cast<int>(a_event->numArg);
#ifdef SSC_DIAGNOSTICS
    if (Diagnostics::IsReference() && inputID >= 0 && (inputID == g_SneakActionID || inputID == g_SprintActionID) &&
        (eventName == "InputManager_ActionTriggered" || eventName == "InputManager_ActionReleased")) {
        Diagnostics::OnActionIgnored(inputID);
        return RE::BSEventNotifyControl::kContinue;
    }
#endif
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
#ifdef SSC_DIAGNOSTICS
    Diagnostics::OnPoll();
#endif
    TrackPlayerState();
#ifdef SSC_DIAGNOSTICS
    if (Diagnostics::IsReference()) return;
#endif

    auto* ui = RE::UI::GetSingleton();
    const bool paused = ui && ui->GameIsPaused();
    const bool moving = IsPlayerMovingNow();
    const bool sprinting = IsSprintingNow();

    // Every frame, held or not, so the movement edge is tracked before the next hold.
    if (g_sprintIntent.Update(paused, moving, sprinting, now()) == SSC::SprintIntent::Action::Press) {
        RePressSprint(g_sprintIntent.PressAttempts());  // the Down replaces this frame's Held
    } else {
        SendSprintHeld();
    }
}

bool InputListener::IsTryingToSprint() { return g_sprintIntent.IsTrying(now()); }

#ifdef SSC_DIAGNOSTICS
bool InputListener::IsOwnEvent(const RE::InputEvent* a_event) {
    return a_event && (a_event == g_sprintEvent || a_event == g_sneakEvent);
}

void InputListener::ReleaseHeldSprint() {
    if (g_sprintIntent.IsHeld()) StopSprint();
}

bool InputListener::IsPlayerMoving() { return IsPlayerMovingNow(); }
#endif
