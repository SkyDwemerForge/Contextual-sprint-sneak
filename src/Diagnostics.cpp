#ifdef SSC_DIAGNOSTICS

    #include "Diagnostics.h"

    #include <algorithm>
    #include <array>
    #include <atomic>
    #include <cctype>
    #include <chrono>
    #include <cmath>
    #include <format>
    #include <fstream>
    #include <mutex>
    #include <optional>
    #include <string>

    #include "HookUtil.hpp"
    #include "InputListener.h"

namespace Diagnostics {
    namespace {
        using Clock = std::chrono::steady_clock;

        constexpr auto kOptionsPath = "Data/SKSE/Plugins/SprintSneakContextual_Debug.ini";

        constexpr RE::FormID kCriticalCharge = 0xCB406;
        constexpr RE::FormID kGreatCriticalCharge = 0xCB407;
        constexpr RE::FormID kShieldCharge = 0x58F6A;
        constexpr RE::FormID kSilentRoll = 0x105F23;

        std::atomic<TestMode> g_mode{TestMode::Ssc};
        std::string g_scenario = "none";

        // The thread that polls input. Conditions are only evaluated on it.
        std::atomic<DWORD> g_mainThread{0};

        bool IsMainThread() { return g_mainThread.load() == GetCurrentThreadId(); }

        // A signal that may be unreadable, printed as "n/a".
        using Signal = std::optional<bool>;

        std::string_view Text(Signal a_signal) { return !a_signal ? "n/a" : *a_signal ? "1" : "0"; }

        // --- Options ------------------------------------------------------------------------------

        std::string Trim(std::string_view a_text) {
            const auto first = a_text.find_first_not_of(" \t\r\n");
            if (first == std::string_view::npos) return {};
            const auto last = a_text.find_last_not_of(" \t\r\n");
            return std::string(a_text.substr(first, last - first + 1));
        }

        std::string ToLower(std::string_view a_text) {
            std::string result(a_text);
            std::ranges::transform(result, result.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return result;
        }

        bool IsValidScenario(std::string_view a_text) {
            return !a_text.empty() && std::ranges::all_of(a_text, [](unsigned char c) {
                return (c < 0x80 && std::isalnum(c)) || c == '-';
            });
        }

        struct Options {
            TestMode mode = TestMode::Ssc;
            std::string scenario = "none";
        };

        Options ReadOptions() {
            Options options;
            std::ifstream in(kOptionsPath);
            std::string line;
            std::string section;
            bool firstLine = true;
            while (std::getline(in, line)) {
                // Some editors save the file with a UTF-8 byte order mark.
                if (firstLine && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
                firstLine = false;

                const auto text = Trim(std::string_view(line).substr(0, line.find(';')));
                if (text.starts_with('[') && text.ends_with(']')) {
                    section = ToLower(text);
                    continue;
                }
                const auto separator = text.find('=');
                if (section != "[debug]" || separator == std::string::npos) continue;

                const auto key = ToLower(Trim(std::string_view(text).substr(0, separator)));
                const auto value = Trim(std::string_view(text).substr(separator + 1));
                if (key == "bvanillareference") {
                    const auto flag = ToLower(value);
                    options.mode = flag == "true" || flag == "1" ? TestMode::Ref : TestMode::Ssc;
                } else if (key == "sscenario") {
                    options.scenario = IsValidScenario(value) ? value : "none";
                }
            }
            return options;
        }

        // --- Conditions ---------------------------------------------------------------------------

        // The IsSprinting condition of Critical Charge: the game's own check, as perks use it.
        RE::TESConditionItem* g_sprintingItem = nullptr;

        // The perk owner tab of the first entry that checks IsSprinting.
        RE::TESCondition* FindSprintConditions(RE::BGSPerk* a_perk) {
            if (!a_perk) return nullptr;
            for (auto* entry : a_perk->perkEntries) {
                if (!entry || entry->GetType() != RE::PERK_ENTRY_TYPE::kEntryPoint) continue;
                auto& conditions = static_cast<RE::BGSEntryPointPerkEntry*>(entry)->conditions;
                if (conditions.empty()) continue;
                for (auto* item = conditions[0].head; item; item = item->next) {
                    if (item->data.functionData.function == RE::FUNCTION_DATA::FunctionID::kIsSprinting) {
                        return &conditions[0];
                    }
                }
            }
            return nullptr;
        }

        // Main thread only.
        Signal IsSprintingCondition(RE::PlayerCharacter* a_player) {
            if (!g_sprintingItem) return std::nullopt;
            RE::ConditionCheckParams params(a_player, a_player);
            return g_sprintingItem->IsTrue(params);
        }

        std::string DescribeConditions(const RE::TESCondition& a_conditions, RE::PlayerCharacter* a_player) {
            std::string result;
            for (auto* item = a_conditions.head; item; item = item->next) {
                RE::ConditionCheckParams params(a_player, a_player);
                std::format_to(std::back_inserter(result), "{}{}:{}", result.empty() ? "" : ",",
                               std::to_underlying(item->data.functionData.function.get()),
                               item->IsTrue(params) ? 1 : 0);
            }
            return result.empty() ? "none" : result;
        }

        // One line: a perk (0 = none) and the conditions of an idle, or of the perk itself (idle 0).
        void LogPerk(RE::PlayerCharacter* a_player, RE::FormID a_perkID, RE::FormID a_idleID, bool a_late) {
            auto* perk = a_perkID ? RE::TESForm::LookupByID<RE::BGSPerk>(a_perkID) : nullptr;
            const Signal has = perk ? Signal{a_player->HasPerk(perk)} : std::nullopt;

            const RE::TESCondition* conditions = nullptr;
            if (a_idleID) {
                auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(a_idleID);
                conditions = idle ? &idle->conditions : nullptr;
            } else {
                conditions = FindSprintConditions(perk);
            }
            const Signal result = conditions ? Signal{conditions->IsTrue(a_player, a_player)} : std::nullopt;

            spdlog::info("[Diag][{}] perk perk={} has={} idle={} result={} items={} late={}", ModeName(),
                         a_perkID ? std::format("{:08X}", a_perkID) : "none", Text(has),
                         a_idleID ? std::format("{:08X}", a_idleID) : "none", Text(result),
                         conditions ? DescribeConditions(*conditions, a_player) : "n/a", a_late ? 1 : 0);
        }

        // What to evaluate: what the game chooses from when a sprint starts, or when an attack starts
        // during a sprint.
        enum PerkCheck : std::uint32_t { kSprintStart = 1 << 0, kSprintAttack = 1 << 1 };

        // Checks asked for outside the main thread, evaluated by the next poll.
        std::atomic<std::uint32_t> g_pendingChecks{0};

        void LogPerks(std::uint32_t a_checks, bool a_late) {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player || !IsConfirmedRuntime()) return;

            if (a_checks & kSprintStart) {
                LogPerk(player, kShieldCharge, 0x1050F5, a_late);
                LogPerk(player, kSilentRoll, 0x1050F4, a_late);
                LogPerk(player, 0, 0x1050F3, a_late);
            }
            if (a_checks & kSprintAttack) {
                LogPerk(player, kCriticalCharge, 0, a_late);
                for (const RE::FormID idle : {0xEC3CC, 0xEC3CD, 0xF0A3D, 0xF0A3E}) {
                    LogPerk(player, kCriticalCharge, idle, a_late);
                }
                LogPerk(player, kGreatCriticalCharge, 0, a_late);
                for (const RE::FormID idle : {0xEC3CE, 0xEC3CF, 0x1038BF}) {
                    LogPerk(player, kGreatCriticalCharge, idle, a_late);
                }
            }
        }

        void RequestPerks(std::uint32_t a_checks) {
            if (IsMainThread()) {
                LogPerks(a_checks, false);
            } else {
                g_pendingChecks.fetch_or(a_checks);
            }
        }

        // --- State --------------------------------------------------------------------------------

        Signal ReadGraphBool(const RE::Actor* a_actor, const char* a_name) {
            bool value = false;
            if (!a_actor->GetGraphVariableBool(a_name, value)) return std::nullopt;
            return value;
        }

        float GetStamina(RE::Actor* a_actor) {
            return a_actor->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina);
        }

        float GetMaxStamina(RE::Actor* a_actor) {
            // GetActorValueMax adds the temporary modifiers, but needs an id the mod does not use.
            return IsConfirmedRuntime() ? a_actor->GetActorValueMax(RE::ActorValue::kStamina)
                                        : a_actor->AsActorValueOwner()->GetPermanentActorValue(RE::ActorValue::kStamina);
        }

        // The signals whose changes are logged.
        struct Snapshot {
            bool bit = false;
            bool flag = false;
            Signal cond;
            Signal graph;
            bool sneak = false;
            bool held = false;
            Signal block;
            std::uint32_t attack = 0;
            bool stagger = false;
            std::uint32_t weapon = 0;
            bool move = false;
            bool menu = false;

            bool operator==(const Snapshot&) const = default;

            // "held" is the button, not the sprint, so it is not one of the sprint signals.
            [[nodiscard]] bool AnySprint() const {
                return bit || flag || cond.value_or(false) || graph.value_or(false);
            }
        };

        struct MountSnapshot {
            bool bit = false;
            Signal graph;

            bool operator==(const MountSnapshot&) const = default;
            [[nodiscard]] bool AnySprint() const { return bit || graph.value_or(false); }
        };

        // Idle -> Draining -> Recovering -> Idle. One sample every 100 ms outside Idle.
        struct StaminaTrack {
            enum class Phase { Idle, Draining, Recovering };

            Phase phase = Phase::Idle;
            Clock::time_point lastSample{};

            void Update(std::string_view a_who, RE::Actor* a_actor, bool a_sprinting) {
                const float value = GetStamina(a_actor);
                const float max = GetMaxStamina(a_actor);
                const auto previous = phase;
                if (a_sprinting) {
                    phase = Phase::Draining;
                } else if (phase == Phase::Draining) {
                    phase = Phase::Recovering;
                }
                if (phase == Phase::Idle) return;

                const bool full = phase == Phase::Recovering && value >= max - 0.01f;
                const auto now = Clock::now();
                // Phase changes and the last value are sampled at once: they bound the measurements.
                if (full || phase != previous || now - lastSample >= std::chrono::milliseconds(100)) {
                    lastSample = now;
                    spdlog::info("[Diag][{}] stamina who={} value={:.2f} max={:.2f} phase={}", ModeName(), a_who,
                                 value, max, phase == Phase::Draining ? "drain" : "recover");
                }
                if (full) phase = Phase::Idle;
            }
        };

        std::optional<Snapshot> g_player;
        StaminaTrack g_playerStamina;

        // The horse is followed for a while after dismounting, to see whether its sprint gets stuck.
        constexpr auto kDismountFollow = std::chrono::seconds(5);
        RE::ActorHandle g_mountHandle;
        std::optional<MountSnapshot> g_mount;
        StaminaTrack g_mountStamina;
        Clock::time_point g_lastMounted{};

        void ForgetMount() {
            g_mountHandle.reset();
            g_mount.reset();
            g_mountStamina = {};
        }

        std::uint32_t StateWord(const auto& a_state) { return std::bit_cast<std::uint32_t>(a_state); }

        void PollPlayer(RE::PlayerCharacter* a_player, bool a_paused) {
            auto* state = a_player->AsActorState();
            const auto* controls = RE::PlayerControls::GetSingleton();

            Snapshot now;
            now.bit = state->IsSprinting();
            now.flag = a_player->GetPlayerFlags().isSprinting;
            now.cond = IsSprintingCondition(a_player);
            now.graph = ReadGraphBool(a_player, "IsSprinting");
            now.sneak = state->IsSneaking();
            now.held = controls && controls->sprintHandler && controls->sprintHandler->heldStateActive;
            now.block = ReadGraphBool(a_player, "IsBlocking");
            now.attack = static_cast<std::uint32_t>(state->GetAttackState());
            now.stagger = state->IsStaggered();
            now.weapon = static_cast<std::uint32_t>(state->GetWeaponState());
            now.move = InputListener::IsPlayerMoving();
            now.menu = a_paused;

            // The first snapshot after a load is only the baseline.
            if (g_player && now != *g_player) {
                spdlog::info(
                    "[Diag][{}] state who=player bit={} flag={} cond={} graph={} sneak={} held={} block={} "
                    "attack={} stagger={} weapon={} move={} menu={} speed={:.1f} s1={:08X} s2={:08X} stamina={:.2f}",
                    ModeName(), Text(now.bit), Text(now.flag), Text(now.cond), Text(now.graph), Text(now.sneak),
                    Text(now.held), Text(now.block), now.attack, Text(now.stagger), now.weapon, Text(now.move),
                    Text(now.menu), state->DoGetMovementSpeed(), StateWord(state->actorState1),
                    StateWord(state->actorState2), GetStamina(a_player));
            }
            g_player = now;

            if (!a_paused) g_playerStamina.Update("player", a_player, now.AnySprint());
        }

        void PollMount(RE::PlayerCharacter* a_player, bool a_paused) {
            RE::NiPointer<RE::Actor> mount;
            if (a_player->IsOnMount() && a_player->GetMount(mount) && mount) {
                const auto handle = mount->GetHandle();
                if (handle != g_mountHandle) {
                    ForgetMount();
                    g_mountHandle = handle;
                }
                g_lastMounted = Clock::now();
            } else {
                mount = g_mountHandle.get();
                const bool follow = mount && g_mount && g_mount->AnySprint() &&
                                    Clock::now() - g_lastMounted < kDismountFollow;
                if (!follow) {
                    if (g_mountHandle) ForgetMount();
                    return;
                }
            }

            auto* state = mount->AsActorState();
            MountSnapshot now;
            now.bit = state->IsSprinting();
            now.graph = ReadGraphBool(mount.get(), "IsSprinting");

            if (g_mount && now != *g_mount) {
                spdlog::info("[Diag][{}] state who=mount bit={} graph={} speed={:.1f} stamina={:.2f}", ModeName(),
                             Text(now.bit), Text(now.graph), state->DoGetMovementSpeed(), GetStamina(mount.get()));
            }
            g_mount = now;

            if (!a_paused) g_mountStamina.Update("mount", mount.get(), now.AnySprint());
        }

        // --- Input events -------------------------------------------------------------------------

        // Held events arrive every frame, so a run of equal ones becomes one line with a count.
        struct HeldRun {
            std::uint32_t count = 0;
            bool accepted = false;
            std::uint32_t device = 0;
            std::uint32_t id = 0;
            Clock::time_point last{};
        };

        constexpr auto kHeldRunTimeout = std::chrono::milliseconds(250);

        std::mutex g_inputLock;
        std::array<HeldRun, 4> g_heldRuns;  // [event * 2 + source]

        void LogInput(std::size_t a_slot, char a_type, std::uint32_t a_device, std::uint32_t a_id, bool a_accepted,
                      std::uint32_t a_count) {
            spdlog::info("[Diag][{}] input event={} src={} type={} dev={} id={} accepted={} count={}", ModeName(),
                         a_slot / 2 == 0 ? "Sprint" : "Sneak", a_slot % 2 == 0 ? "ssc" : "real", a_type, a_device,
                         a_id, a_accepted ? 1 : 0, a_count);
        }

        void EndHeldRun(std::size_t a_slot) {
            auto& run = g_heldRuns[a_slot];
            if (run.count > 0) LogInput(a_slot, 'H', run.device, run.id, run.accepted, run.count);
            run = {};
        }

        void EndHeldRuns(bool a_all) {
            const std::scoped_lock lock(g_inputLock);
            for (std::size_t slot = 0; slot < g_heldRuns.size(); ++slot) {
                if (a_all || Clock::now() - g_heldRuns[slot].last > kHeldRunTimeout) EndHeldRun(slot);
            }
        }

        // --- Movement while sprint is pressed -----------------------------------------------------

        // The game may ignore a Sprint press depending on how the player is moving, so the movement
        // input is recorded at each accepted Down and then every 100 ms while the button is held.
        std::atomic_bool g_sprintPressed{false};
        Clock::time_point g_lastMoveInput{};

        void LogMoveInput(RE::PlayerCharacter* a_player, bool a_down) {
            const auto* controls = RE::PlayerControls::GetSingleton();
            if (!controls) return;
            g_lastMoveInput = Clock::now();

            auto* state = a_player->AsActorState();
            const auto& input = controls->data.moveInputVec;
            spdlog::info("[Diag][{}] moveinput down={} x={:.3f} y={:.3f} len={:.3f} running={} speed={:.1f} s1={:08X} bit={}",
                         ModeName(), a_down ? 1 : 0, input.x, input.y, std::hypot(input.x, input.y),
                         controls->data.running ? 1 : 0, state->DoGetMovementSpeed(), StateWord(state->actorState1),
                         state->IsSprinting() ? 1 : 0);
        }

        // --- Sprint direction ---------------------------------------------------------------------

        float ToDegrees(float a_radians) {
            const float degrees = std::fmod(RE::rad_to_deg(a_radians), 360.0f);
            return degrees < 0.0f ? degrees + 360.0f : degrees;
        }

        // The horizontal angle of the camera, which TDM keeps relative to the character.
        std::optional<float> GetCameraYaw(const RE::PlayerCharacter* a_player) {
            const auto* camera = RE::PlayerCamera::GetSingleton();
            const auto* state = camera ? camera->currentState.get() : nullptr;
            if (!state || state->id != RE::CameraState::kThirdPerson) return std::nullopt;
            return a_player->data.angle.z + static_cast<const RE::ThirdPersonState*>(state)->freeRotation.x;
        }

        std::string_view PhaseName(SSC::SprintDirection::Phase a_phase) {
            using Phase = SSC::SprintDirection::Phase;
            return a_phase == Phase::Running ? "running" : a_phase == Phase::Attack ? "attack" : "idle";
        }

        struct DirectionTrack {
            SSC::SprintDirection::Phase phase{};
            bool active = false;
            Clock::time_point last{};
            RE::NiPoint3 position{};
        };
        DirectionTrack g_directionTrack;

        // --- Hooks --------------------------------------------------------------------------------

        bool IsSprintStartEvent(std::string_view a_lower) {
            return a_lower == "sprintstart" || a_lower == "sneaksprintstartroll" || a_lower == "blockbashsprint";
        }

        bool IsAttackEvent(std::string_view a_lower) {
            return a_lower.starts_with("attackstart") || a_lower.starts_with("attackpowerstart") ||
                   a_lower.starts_with("bfcoattack");
        }

        bool IsLoggedEvent(std::string_view a_lower) {
            return IsAttackEvent(a_lower) || a_lower.contains("sprint") || a_lower.contains("sneak") ||
                   a_lower.starts_with("jump") || a_lower.starts_with("blockbash");
        }

        struct NotifyAnimationGraphHook {
            using Fn = bool (*)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&);
            static inline Fn _orig{nullptr};

            static bool thunk(RE::IAnimationGraphManagerHolder* a_this, const RE::BSFixedString& a_eventName) {
                auto* player = RE::PlayerCharacter::GetSingleton();
                if (!player || a_this != static_cast<RE::IAnimationGraphManagerHolder*>(player)) {
                    return _orig(a_this, a_eventName);
                }

                const std::string name = a_eventName.c_str() ? a_eventName.c_str() : "";
                const auto lower = ToLower(name);
                if (!IsLoggedEvent(lower)) return _orig(a_this, a_eventName);

                // Before the original, while the state is still the one the game chose the idle in.
                const bool main = IsMainThread();
                if (IsSprintStartEvent(lower)) {
                    RequestPerks(kSprintStart);
                } else if (IsAttackEvent(lower)) {
                    const bool sprinting = player->AsActorState()->IsSprinting() ||
                                           (main && IsSprintingCondition(player).value_or(false));
                    if (sprinting) RequestPerks(kSprintAttack);
                }

                const bool accepted = _orig(a_this, a_eventName);
                spdlog::info("[Diag][{}] anim event={} accepted={} main={}", ModeName(), name, accepted ? 1 : 0,
                             main ? 1 : 0);
                return accepted;
            }

            static void Install() {
                REL::Relocation<std::uintptr_t> vtbl{RE::VTABLE_PlayerCharacter[3]};
                _orig = reinterpret_cast<Fn>(vtbl.write_vfunc(1, thunk));
            }
        };

        struct HitDataPopulateHook {
            static inline void (*func)(RE::HitData*, RE::Actor*, RE::Actor*, RE::InventoryEntryData*, bool){nullptr};

            static void thunk(RE::HitData* a_this, RE::Actor* a_aggressor, RE::Actor* a_target,
                              RE::InventoryEntryData* a_weapon, bool a_leftHand) {
                func(a_this, a_aggressor, a_target, a_weapon, a_leftHand);

                auto* player = RE::PlayerCharacter::GetSingleton();
                if (!a_this || !player || a_aggressor != player) return;

                const auto* attack = a_this->attackData.get();
                const auto* type = attack ? attack->data.attackType : nullptr;
                const char* attackName = attack ? attack->event.c_str() : nullptr;
                const char* target = a_target ? a_target->GetName() : nullptr;
                const auto& flags = a_this->flags;
                using Flag = RE::HitData::Flag;

                spdlog::info(
                    "[Diag][{}] hit target=\"{}\" attack={} type={} crit={} sneakAttack={} sneakBonus={:.1f} "
                    "power={} cond={} damage={:.1f} yaw={:.1f}",
                    ModeName(), target ? target : "", attackName && *attackName ? attackName : "none",
                    type ? std::format("{:08X}", type->GetFormID()) : "n/a", flags.any(Flag::kCritical) ? 1 : 0,
                    flags.any(Flag::kSneakAttack) ? 1 : 0, a_this->sneakAttackBonus,
                    flags.any(Flag::kPowerAttack) ? 1 : 0,
                    Text(IsMainThread() ? IsSprintingCondition(player) : std::nullopt), a_this->totalDamage,
                    ToDegrees(player->data.angle.z));
            }

            static void Install() {
                // HitData::Populate (SE 42832 / AE 44001, as in CommonLib).
                Hook::stl::write_detour<HitDataPopulateHook>(REL::RelocationID(42832, 44001));
            }
        };
    }

    bool IsReference() { return g_mode.load() == TestMode::Ref; }

    std::string_view ModeName() { return IsReference() ? "ref" : "ssc"; }

    bool IsConfirmedRuntime() { return REL::Module::get().version() == SKSE::RUNTIME_SSE_1_7_104; }

    void LoadMode() {
        // Close what belongs to the previous mode before printing the new one.
        EndHeldRuns(true);

        auto options = ReadOptions();
        if (options.mode != g_mode.load()) {
            InputListener::ReleaseHeldSprint();
        }
        g_mode.store(options.mode);
        g_scenario = std::move(options.scenario);

        g_pendingChecks.store(0);
        g_sprintPressed.store(false);
        g_player.reset();
        g_playerStamina = {};
        g_directionTrack = {};
        ForgetMount();

        spdlog::info("[Diag] mode={} scenario={} runtime={}", ModeName(), g_scenario,
                     REL::Module::get().version().string("."));
    }

    void CacheForms() {
        if (!IsConfirmedRuntime()) return;

        const auto* conditions = FindSprintConditions(RE::TESForm::LookupByID<RE::BGSPerk>(kCriticalCharge));
        for (auto* item = conditions ? conditions->head : nullptr; item; item = item->next) {
            if (item->data.functionData.function == RE::FUNCTION_DATA::FunctionID::kIsSprinting) {
                g_sprintingItem = item;
                return;
            }
        }
    }

    void OnPoll() {
        g_mainThread.store(GetCurrentThreadId());
        EndHeldRuns(false);

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->Is3DLoaded()) return;

        if (const auto checks = g_pendingChecks.exchange(0)) LogPerks(checks, true);

        auto* ui = RE::UI::GetSingleton();
        const bool paused = ui && ui->GameIsPaused();
        PollPlayer(player, paused);
        PollMount(player, paused);
        if (!paused && g_sprintPressed.load() && Clock::now() - g_lastMoveInput >= std::chrono::milliseconds(100)) {
            LogMoveInput(player, false);
        }
    }

    void OnCanProcess(const RE::InputEvent* a_event, bool a_accepted) {
        const auto* button = a_event ? a_event->AsButtonEvent() : nullptr;
        if (!button) return;

        const char* userEvent = button->QUserEvent().c_str();
        const std::string_view name = userEvent ? userEvent : "";
        const bool sprint = name == "Sprint";
        if (!sprint && name != "Sneak") return;

        const bool own = InputListener::IsOwnEvent(a_event);
        const std::size_t slot = (sprint ? 0u : 2u) + (own ? 0u : 1u);
        const float value = button->Value();
        const char type = value <= 0.0f ? 'U' : button->HeldDuration() > 0.0f ? 'H' : 'D';
        const auto device = static_cast<std::uint32_t>(button->GetDevice());
        const auto id = button->GetIDCode();
        {
            const std::scoped_lock lock(g_inputLock);
            auto& run = g_heldRuns[slot];
            if (type != 'H') {
                EndHeldRun(slot);
                LogInput(slot, type, device, id, a_accepted, 1);
            } else {
                if (run.accepted != a_accepted || run.device != device || run.id != id) EndHeldRun(slot);
                ++run.count;
                run.accepted = a_accepted;
                run.device = device;
                run.id = id;
                run.last = Clock::now();
            }
        }

        if (!sprint || !a_accepted) return;
        g_sprintPressed.store(type != 'U');
        if (type == 'D') {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (player && IsMainThread()) LogMoveInput(player, true);
            RequestPerks(kSprintStart);
        }
    }

    void OnActionIgnored(int a_id) { spdlog::info("[Diag][{}] action ignored id={}", ModeName(), a_id); }

    void OnDirection(const RE::PlayerCharacter* a_player, const DirectionSample& a_sample) {
        auto& track = g_directionTrack;
        const bool changed = a_sample.phase != track.phase;
        const bool active = a_sample.phase != SSC::SprintDirection::Phase::Idle || a_sample.sprintWanted;
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double>(now - track.last).count();
        if (!changed && (!active || seconds < 0.1)) return;

        // Measured from the previous line, so only between lines of the same stretch.
        const auto position = a_player->GetPosition();
        const bool measured = track.active && seconds > 0.0 && seconds < 0.5;
        const double speed =
            std::hypot(position.x - track.position.x, position.y - track.position.y) / std::max(seconds, 0.001);

        const auto angle = [](std::optional<float> a_radians) {
            return a_radians ? std::format("{:.1f}", ToDegrees(*a_radians)) : std::string("n/a");
        };
        const auto camera = GetCameraYaw(a_player);
        const bool moving = a_sample.rawX != 0.0f || a_sample.rawY != 0.0f;
        const auto wanted =
            camera && moving ? std::optional{*camera + std::atan2(a_sample.rawX, a_sample.rawY)} : std::nullopt;

        spdlog::info(
            "[Diag][{}] dir phase={} raw={:.2f},{:.2f} want={} yaw={} cam={} speed={} sprint={} attack={} lock={} "
            "ok={} mode={} blocked={}",
            ModeName(), PhaseName(a_sample.phase), a_sample.rawX, a_sample.rawY, angle(wanted),
            angle(a_player->data.angle.z), angle(camera), measured ? std::format("{:.1f}", speed) : "n/a",
            a_sample.sprinting ? 1 : 0, a_sample.attack, Text(a_sample.lock), Text(a_sample.accepted), a_sample.mode,
            a_sample.blockedBy);

        track = {a_sample.phase, active, now, position};
    }

    void InstallHooks() {
        if (!IsConfirmedRuntime()) {
            spdlog::warn("[Diag] game version not confirmed: no anim, perk or hit lines, and cond is n/a");
            return;
        }
        NotifyAnimationGraphHook::Install();
        HitDataPopulateHook::Install();
    }
}

#endif
