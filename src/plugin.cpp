#include "Diagnostics.h"
#include "DirectionalSprint.h"
#include "Hooks.h"
#include "InputListener.h"
#include "InputManagerAPI.h"
#include "PCH.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#ifndef DLLEXPORT
    #include "REL/Relocation.h"
#endif
#ifndef DLLEXPORT
    #define DLLEXPORT __declspec(dllexport)
#endif

int g_SprintActionID = -1;
int g_SneakActionID = -1;

namespace {
    void InitializeLogger() {
        if (auto path = SKSE::log::log_directory()) {
            *path /= "SprintSneakContextual.log";
            auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
            auto logger = std::make_shared<spdlog::logger>("global", sink);
            spdlog::set_default_logger(logger);
            spdlog::set_level(spdlog::level::info);
            spdlog::flush_on(spdlog::level::info);
            spdlog::info("[CSS] Logger inicializado.");
        }
    }

    int FindOrCreateAction(InputManagerAPI::IInputManager* api, const char* name) {
        const size_t count = api->GetInputCount(0);

        for (size_t i = 0; i < count; ++i) {
            const char* existing = api->GetInputName(0, static_cast<int>(i));
            if (existing && std::strcmp(existing, name) == 0) return static_cast<int>(i);
        }

        return api->CreateInput(0, name);
    }

    // Records, per action, that the default bindings were already handled once. Without it the
    // only hint was "no keyboard key", which also matches a user who cleared the keyboard key on
    // purpose (e.g. gamepad-only), and their whole mapping was overwritten on every launch.
    constexpr auto kDefaultsStatePath = "Data/SKSE/Plugins/SprintSneakContextual.ini";

    struct DefaultsState {
        bool sneakApplied = false;
        bool sprintApplied = false;

        bool operator==(const DefaultsState&) const = default;
    };

    std::string Trim(std::string_view text) {
        const auto first = text.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos) return {};
        const auto last = text.find_last_not_of(" \t\r\n");
        return std::string(text.substr(first, last - first + 1));
    }

    DefaultsState LoadDefaultsState() {
        DefaultsState state;
        std::ifstream in(kDefaultsStatePath);
        std::string line;
        while (std::getline(in, line)) {
            const auto separator = line.find('=');
            if (separator == std::string::npos) continue;
            const auto key = Trim(std::string_view(line).substr(0, separator));
            const bool value = Trim(std::string_view(line).substr(separator + 1)) == "1";
            if (key == "SneakDefaultsApplied") state.sneakApplied = value;
            else if (key == "SprintDefaultsApplied") state.sprintApplied = value;
        }
        return state;
    }

    bool SaveDefaultsState(const DefaultsState& state) {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(kDefaultsStatePath).parent_path(), ec);
        std::ofstream out(kDefaultsStatePath, std::ios::trunc);
        if (!out) return false;
        out << "; Sprint Sneak Contextual - internal state, not a settings file.\n"
               "; Key bindings are configured in Input Manager. Delete this file to apply the default\n"
               "; bindings again (only to an action that has no keyboard key and no gamepad button).\n"
               "[Defaults]\n"
            << "SneakDefaultsApplied=" << (state.sneakApplied ? 1 : 0) << '\n'
            << "SprintDefaultsApplied=" << (state.sprintApplied ? 1 : 0) << '\n';
        return out.good();
    }

    void FillSneakDefaults(InputManagerAPI::ActionInfo& info) {
        info.pcMainKey = 56;
        info.pcMainAction = 1;
        info.pcMainTapCount = 1;
        info.gamepadMainKey = 330;
        info.gamepadMainAction = 1;
        info.gamepadMainTapCount = 1;
        info.useCustomTimings = true;
        info.holdDuration = 0.20f;
        info.tapWindow = 0.15f;
    }

    void FillSprintDefaults(InputManagerAPI::ActionInfo& info) {
        info.pcMainKey = 56;
        info.pcMainAction = 2;
        info.gamepadMainKey = 330;
        info.gamepadMainAction = 2;
        info.useCustomTimings = true;
        info.holdDuration = 0.20f;
    }

    // Applies the defaults at most once per action, and only to an action with no bindings at all.
    // Returns true once the defaults no longer need handling, so the caller can record it.
    bool ApplyDefaultsOnce(InputManagerAPI::IInputManager* api, int actionID, const char* name,
                           bool alreadyHandled, void (*fillDefaults)(InputManagerAPI::ActionInfo&)) {
        if (alreadyHandled) {
            spdlog::info("[API] {}: defaults handled on an earlier launch; keeping the current mapping.", name);
            return true;
        }

        auto info = api->GetActionInfo(actionID);
        if (!info.isValid) {
            spdlog::error("[API] {}: action {} is not valid; defaults not applied.", name, actionID);
            return false;
        }

        // A configured sequence is reported here through its projected key, so a sequence-only
        // action is not mistaken for an empty one.
        if (info.pcMainKey != 0 || info.gamepadMainKey != 0) {
            spdlog::info("[API] {}: existing mapping found (keyboard key {}, gamepad key {}); defaults not applied.",
                         name, info.pcMainKey, info.gamepadMainKey);
            return true;
        }

        info.id = actionID;
        info.name = name;
        fillDefaults(info);
        info.isValid = true;
        if (!api->UpdateActionMapping(actionID, info)) {
            spdlog::error("[API] {}: Input Manager rejected the default mapping; will retry on next launch.", name);
            return false;
        }

        spdlog::info("[API] {}: action had no bindings; default mapping applied.", name);
        return true;
    }

    void SetupInputManagerAPI() {
        using namespace InputManagerAPI;
        auto* api = RequestAPIDirect();
        if (!api) {
            spdlog::error("[API] Failed to obtain InputManager API!");
            return;
        }
        spdlog::info("[API] InputManager API obtained successfully!");

        const auto savedState = LoadDefaultsState();
        auto state = savedState;

        g_SneakActionID = FindOrCreateAction(api, "Sneak");
        if (g_SneakActionID >= 0) {
            api->UpdateListener(0, g_SneakActionID, "SprintSneakContextual", "Tap to Sneak", true);
            state.sneakApplied =
                ApplyDefaultsOnce(api, g_SneakActionID, "Sneak", state.sneakApplied, FillSneakDefaults);
        } else {
            spdlog::error("[API] Could not find or create the \"Sneak\" action.");
        }

        g_SprintActionID = FindOrCreateAction(api, "Sprint");
        if (g_SprintActionID >= 0) {
            api->UpdateListener(0, g_SprintActionID, "SprintSneakContextual", "Hold to Sprint", true);
            state.sprintApplied =
                ApplyDefaultsOnce(api, g_SprintActionID, "Sprint", state.sprintApplied, FillSprintDefaults);
        } else {
            spdlog::error("[API] Could not find or create the \"Sprint\" action.");
        }

        if (state != savedState && !SaveDefaultsState(state)) {
            spdlog::error("[API] Could not write {}; defaults may be checked again on next launch.",
                          kDefaultsStatePath);
        }
        spdlog::info("[API] Actions configured.");
    }

    void GlobalMessageHandler(SKSE::MessagingInterface::Message* msg) {
        if (!msg) return;

        switch (msg->type) {
            case SKSE::MessagingInterface::kNewGame:
            case SKSE::MessagingInterface::kPostLoadGame: {
                static bool s_apiInitialized = false;
                if (!s_apiInitialized) {
                    spdlog::info("[MSG] Getting the API");
                    SetupInputManagerAPI();
                    s_apiInitialized = true;
                }
#ifdef SSC_DIAGNOSTICS
                Diagnostics::LoadMode();
#endif
                DirectionalSprint::Reset();
                DirectionalSprint::LoadSettings();
                break;
            }
            case SKSE::MessagingInterface::kDataLoaded: {
                spdlog::info("[MSG] kDataLoaded");
#ifdef SSC_DIAGNOSTICS
                Diagnostics::CacheForms();
                Diagnostics::LoadMode();
#endif
                DirectionalSprint::Init();
                Hooks::Install_Hooks();
                spdlog::info("[MSG] Hooks installed.");
                InputListener::InputListener::Register();
                spdlog::info("[MSG] Listener registered.");
                break;
            }
            default:
                break;
        }
    }

}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* skse) {
    SKSE::Init(skse);
    InitializeLogger();
    if (const auto mi = SKSE::GetMessagingInterface()) {
        mi->RegisterListener(GlobalMessageHandler);
    }

    return true;
}