#include "DirectionalSprint.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <typeinfo>

#include "Diagnostics.h"
#include "HookUtil.hpp"
#include "InputListener.h"
#include "PCH.h"
#include "SprintDirection.h"

// The TDM header is an unmodified copy and passes a narrow string, but this project is Unicode.
#pragma push_macro("GetModuleHandle")
#undef GetModuleHandle
#define GetModuleHandle GetModuleHandleA
#include "TrueDirectionalMovementAPI.h"
#pragma pop_macro("GetModuleHandle")

namespace DirectionalSprint {
    namespace {
        constexpr auto kSettingsPath = "Data/SKSE/Plugins/SprintSneakContextual_Settings.ini";
        constexpr auto kLockRotation = "TDM_LockRotation";
        constexpr auto kDodge = "TDM_Dodge";

        TDM_API::IVTDM3* g_tdm = nullptr;
        RE::ThumbstickEvent* g_forwardEvent = nullptr;
        SSC::SprintDirection g_direction;

        bool g_enabled = true;

        // TDM ignored the forward direction this many frames in a row: it no longer works as expected.
        constexpr int kMaxRejected = 3;
        int g_rejected = 0;

        // Whether this mod turned TDM_LockRotation on. It is only turned off in that case.
        bool g_ownsLock = false;

        // Whether the player counts as running although moving slowly. Read by other threads.
        std::atomic_bool g_countsAsRunning{false};

        // Without this the sprint never starts straight backwards: see SSC::kMinRunInput.
        struct IsRunningHook {
            static inline bool (*func)(const RE::Actor*){nullptr};

            static bool thunk(const RE::Actor* a_this) {
                if (g_countsAsRunning.load(std::memory_order_relaxed) && a_this == RE::PlayerCharacter::GetSingleton()) {
                    return true;
                }
                return func(a_this);
            }

            static void Install() {
                // Actor::IsRunning, as in CommonLib.
                Hook::stl::write_detour<IsRunningHook>(REL::RelocationID(36252, 37234));
            }
        };

        // --- Setup --------------------------------------------------------------------------------

        // The game versions in which the Address Library ids used here were checked.
        bool IsSupportedRuntime() {
            const auto version = REL::Module::get().version();
            return !REL::Module::IsVR() && version >= SKSE::RUNTIME_SSE_1_5_3 && version <= SKSE::RUNTIME_SSE_1_7_104;
        }

        TDM_API::IVTDM3* RequestAPI() {
            if (!GetModuleHandleA("TrueDirectionalMovement.dll")) return nullptr;
            return static_cast<TDM_API::IVTDM3*>(TDM_API::RequestPluginAPI(TDM_API::InterfaceVersion::V3));
        }

        // CommonLib cannot create this event, so it is built in place, once, and reused. It is never
        // destroyed: the handlers do not take ownership.
        RE::ThumbstickEvent* CreateForwardEvent() {
            alignas(RE::ThumbstickEvent) static std::byte storage[sizeof(RE::ThumbstickEvent)]{};
            auto* event = reinterpret_cast<RE::ThumbstickEvent*>(storage);
            if (!SKSE::stl::emplace_vtable(event)) return nullptr;

            // The id must lead to the right class before any of its functions is called.
            try {
                const std::string_view name = typeid(*event).raw_name();
                if (name != ".?AVThumbstickEvent@@") {
                    spdlog::error("[TDM] unexpected event class {}", name);
                    return nullptr;
                }
            } catch (const std::bad_typeid&) {
                return nullptr;
            }

            event->eventType = RE::INPUT_EVENT_TYPE::kThumbstick;
            event->Init(RE::ThumbstickEvent::InputType::kLeftThumbstick, RE::INPUT_DEVICE::kGamepad, SSC::kForwardX,
                        SSC::kForwardY, "Move");
            return event;
        }

        std::string Normalize(std::string_view a_text) {
            const auto first = a_text.find_first_not_of(" \t\r\n");
            if (first == std::string_view::npos) return {};
            std::string result(a_text.substr(first, a_text.find_last_not_of(" \t\r\n") - first + 1));
            std::ranges::transform(result, result.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return result;
        }

        // On unless the file says otherwise. This mod never writes to the file.
        bool ReadEnabled() {
            bool enabled = true;
            std::ifstream in(kSettingsPath);
            std::string line;
            std::string section;
            bool firstLine = true;
            while (std::getline(in, line)) {
                // Some editors save the file with a UTF-8 byte order mark.
                if (firstLine && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
                firstLine = false;

                const auto text = Normalize(std::string_view(line).substr(0, line.find(';')));
                if (text.starts_with('[')) {
                    section = text;
                    continue;
                }
                const auto separator = text.find('=');
                if (section != "[sprint]" || separator == std::string::npos) continue;
                if (Normalize(std::string_view(text).substr(0, separator)) != "bsprintanydirection") continue;

                const auto value = Normalize(std::string_view(text).substr(separator + 1));
                enabled = value != "false" && value != "0";
            }
            return enabled;
        }

        // --- Game state ---------------------------------------------------------------------------

        std::optional<bool> ReadGraphBool(const RE::Actor* a_actor, const char* a_name) {
            bool value = false;
            if (!a_actor->GetGraphVariableBool(a_name, value)) return std::nullopt;
            return value;
        }

        bool IsThirdPerson() {
            const auto* camera = RE::PlayerCamera::GetSingleton();
            return camera && camera->currentState && camera->currentState->id == RE::CameraState::kThirdPerson;
        }

        bool IsCasting(RE::PlayerCharacter* a_player) {
            for (const auto* caster : a_player->GetActorRuntimeData().magicCasters) {
                if (caster && caster->state != RE::MagicCaster::State::kNone) return true;
            }
            return false;
        }

        // Why the feature must not act now, or nullptr.
        const char* BlockedBy(RE::PlayerCharacter* a_player, const RE::PlayerControlsData& a_controls) {
            const auto* state = a_player->AsActorState();
            if (a_player->IsDead()) return "dead";
            if (state->IsStaggered()) return "stagger";
            if (a_player->IsOnMount()) return "mount";
            if (state->IsSwimming()) return "swim";
            if (state->IsSneaking()) return "sneak";
            if (state->GetWeaponState() != RE::WEAPON_STATE::kDrawn) return "sheathed";
            if (state->GetAttackState() >= RE::ATTACK_STATE_ENUM::kBowDraw) return "aim";
            if (a_controls.autoMove) return "automove";
            if (!IsThirdPerson()) return "camera";
            if (g_tdm->GetTargetLockState()) return "target";
            if (ReadGraphBool(a_player, kDodge).value_or(false)) return "dodge";
            if (ReadGraphBool(a_player, "IsBlocking").value_or(false)) return "block";
            if (IsCasting(a_player)) return "cast";
            return nullptr;
        }

        // --- Actions ------------------------------------------------------------------------------

        // Shows a forward direction to TDM's sprint check. With fovSlideMode on, TDM only records the
        // direction it receives. The copy keeps the player's real input, already processed, intact.
        // Returns whether it was recorded, or nothing if the game is not taking movement input.
        std::optional<bool> SendForward(RE::PlayerControls* a_controls) {
            auto* handler = a_controls->movementHandler;
            if (!handler || !handler->CanProcess(g_forwardEvent)) return std::nullopt;

            RE::PlayerControlsData copy = a_controls->data;
            copy.fovSlideMode = true;
            handler->ProcessThumbstick(g_forwardEvent, &copy);

            const auto input = g_tdm->GetActualMovementInput();
            return input.x == SSC::kForwardX && input.y == SSC::kForwardY;
        }

        // Repeated every frame, because Precision may rewrite the variable during the attack.
        void HoldRotation(RE::PlayerCharacter* a_player) {
            const auto locked = ReadGraphBool(a_player, kLockRotation);
            if (!locked) {
                static bool s_reported = false;
                if (!s_reported) {
                    spdlog::info("[TDM] {} not found (TDM behavior patch missing?); sprint attacks face the crosshair",
                                 kLockRotation);
                    s_reported = true;
                }
                return;
            }
            if (*locked) return;
            if (a_player->SetGraphVariableBool(kLockRotation, true)) g_ownsLock = true;
        }

        void ReleaseRotation(RE::PlayerCharacter* a_player) {
            if (!g_ownsLock) return;
            g_ownsLock = false;
            if (a_player) a_player->SetGraphVariableBool(kLockRotation, false);
        }
    }

    void Init() {
        if (!IsSupportedRuntime()) {
            spdlog::info("[TDM] game version not supported; sprint in any direction is off");
            return;
        }
        auto* api = RequestAPI();
        if (!api) {
            spdlog::info("[TDM] API not found or too old; sprint in any direction is off");
            return;
        }
        g_forwardEvent = CreateForwardEvent();
        if (!g_forwardEvent) {
            spdlog::error("[TDM] could not create the input event; sprint in any direction is off");
            return;
        }
        IsRunningHook::Install();
        g_tdm = api;
        g_enabled = ReadEnabled();
        spdlog::info("[TDM] API found; sprint in any direction is {}", g_enabled ? "on" : "off");
    }

    void LoadSettings() {
        if (!g_tdm) return;
        const bool enabled = ReadEnabled();
        if (enabled == g_enabled) return;
        g_enabled = enabled;
        spdlog::info("[TDM] sprint in any direction is now {}", g_enabled ? "on" : "off");
    }

    void AfterInput() {
        if (!g_tdm) return;

        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* controls = RE::PlayerControls::GetSingleton();
        bool active = g_enabled && player && controls && player->Is3DLoaded();
#ifdef SSC_DIAGNOSTICS
        active = active && !Diagnostics::IsReference();
#endif
        if (!active) {
            Reset();
            return;
        }

        const auto* state = player->AsActorState();
        auto* ui = RE::UI::GetSingleton();
        const char* blockedBy = BlockedBy(player, controls->data);
        const auto mode = g_tdm->GetDirectionalMovementMode();

        SSC::DirectionInput input;
        // Without movement in this frame the player has stopped, whatever was read last.
        if (const auto& move = controls->data.moveInputVec; move.x != 0.0f || move.y != 0.0f) {
            const auto raw = g_tdm->GetActualMovementInput();
            input.rawX = raw.x;
            input.rawY = raw.y;
        }
        input.vanillaStyle = mode == TDM_API::DirectionalMovementMode::kVanillaStyle;
        input.sprinting = state->IsSprinting();
        input.sprintWanted =
            input.sprinting || player->GetPlayerFlags().isSprinting || InputListener::IsTryingToSprint();
        input.attackState = static_cast<std::uint32_t>(state->GetAttackState());
        input.blocked = blockedBy != nullptr;
        input.paused = ui && ui->GameIsPaused();
        input.now = static_cast<float>(RE::GetDurationOfApplicationRunTime()) / 1000.0f;

        const auto phase = g_direction.Update(input);
        g_countsAsRunning.store(g_direction.CountsAsRunning(), std::memory_order_relaxed);

        std::optional<bool> accepted;
        if (g_direction.NeedsForward()) accepted = SendForward(controls);
        if (accepted) g_rejected = *accepted ? 0 : g_rejected + 1;
        if (g_rejected >= kMaxRejected) {
            spdlog::error("[TDM] direction override had no effect; sprint in any direction is off until restart");
            Reset();
            g_tdm = nullptr;
            return;
        }

        if (phase == SSC::SprintDirection::Phase::Attack) {
            HoldRotation(player);
        } else {
            ReleaseRotation(player);
        }

#ifdef SSC_DIAGNOSTICS
        Diagnostics::DirectionSample sample;
        sample.phase = phase;
        sample.rawX = g_direction.RawX();
        sample.rawY = g_direction.RawY();
        sample.sprinting = input.sprinting;
        sample.sprintWanted = input.sprintWanted && !input.paused;
        sample.attack = input.attackState;
        sample.lock = ReadGraphBool(player, kLockRotation);
        sample.accepted = accepted;
        sample.mode = static_cast<std::uint32_t>(mode);
        sample.blockedBy = blockedBy ? blockedBy : "none";
        Diagnostics::OnDirection(player, sample);
#endif
    }

    void Reset() {
        g_direction.Reset();
        g_countsAsRunning.store(false, std::memory_order_relaxed);
        ReleaseRotation(RE::PlayerCharacter::GetSingleton());
    }
}
