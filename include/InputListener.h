#pragma once
#include "PCH.h"

namespace InputListener {
    class InputListener : public RE::BSTEventSink<SKSE::ModCallbackEvent> {
    public:
        static InputListener* GetSingleton() {
            static InputListener singleton;
            return &singleton;
        }

        static void Register() {
            auto eventSource = SKSE::GetModCallbackEventSource();
            if (eventSource) {
                eventSource->AddEventSink(GetSingleton());
            }
        }

        RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* a_event,
                                              RE::BSTEventSource<SKSE::ModCallbackEvent>*) override;
    };

    void UpdateSSC();

    // Whether the Sprint action is held and the mod is still trying to start the sprint.
    [[nodiscard]] bool IsTryingToSprint();

#ifdef SSC_DIAGNOSTICS
    // Whether the event is one of the reused events this mod sends, by pointer. The ownership flags
    // of SSCState.h would not tell: a real key event that arrives during the mod's sprint passes them.
    bool IsOwnEvent(const RE::InputEvent* a_event);

    // Sends the Up of a sprint held by this mod, if there is one.
    void ReleaseHeldSprint();

    bool IsPlayerMoving();
#endif
}