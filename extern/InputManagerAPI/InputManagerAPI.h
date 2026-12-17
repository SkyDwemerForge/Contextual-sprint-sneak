#pragma once

namespace InputManagerAPI {

    constexpr const char* PluginName = "InputManager";
    constexpr uint32_t kAPIVersion1 = 1;
    constexpr uint32_t kAPIVersion2 = 2;
    constexpr uint32_t kMessage_RequestAPI = 8085;
    constexpr uint32_t kMessage_ProvideAPI = 8086;
    constexpr uint32_t kMessage_RequestAPIV2 = 8087;
    constexpr uint32_t kMessage_ProvideAPIV2 = 8088;
    constexpr uint32_t kAPIVersion3 = 3;
    constexpr uint32_t kMessage_RequestAPIV3 = 8089;
    constexpr uint32_t kMessage_ProvideAPIV3 = 8090;

    // Estados de ação: 0 Ignore, 1 Tap, 2 Hold, 3 Gesture, 4 Press, 5 Down, 6 Up.
    constexpr int kActionStateDown = 5;  // somente tecla principal
    constexpr int kActionStateUp = 6;    // somente tecla principal

    constexpr int kMaxSequenceSteps = 8;
    constexpr int kMinSequenceSteps = 2;
    constexpr uint32_t VKEY_DIR_UP = 5000;
    constexpr uint32_t VKEY_DIR_DOWN = 5001;
    constexpr uint32_t VKEY_DIR_LEFT = 5002;
    constexpr uint32_t VKEY_DIR_RIGHT = 5003;
    constexpr uint32_t VKEY_DIR_UPRIGHT = 5004;
    constexpr uint32_t VKEY_DIR_UPLEFT = 5005;
    constexpr uint32_t VKEY_DIR_DOWNRIGHT = 5006;
    constexpr uint32_t VKEY_DIR_DOWNLEFT = 5007;

    struct ActionInfo {
        int id;
        const char* name;
        uint32_t pcMainKey;
        int pcMainAction;
        int pcMainTapCount;     
        uint32_t pcModifierKey;
        int pcModAction;
        int pcModTapCount;      
        uint32_t gamepadMainKey;
        int gamepadMainAction;
        int gamepadMainTapCount;
        uint32_t gamepadModifierKey;
        int gamepadModAction;
        int gamepadModTapCount; 
        int gamepadGestureStick;
        bool useCustomTimings; 
        float holdDuration;     
        float tapWindow;        
        bool isValid;
    };

    struct MotionInfo {
        int id;
        const char* name;
        float timeWindow;
        uint32_t pcSequence[20];
        int pcSequenceLength;
        uint32_t padSequence[20];
        int padSequenceLength;
        bool isValid;
    };

    enum class ActionUpdateCode : uint32_t {
        kSuccess = 0,
        kInvalidActionID,
        kInvalidMapping,
        kInvalidPCGesture,
        kInvalidGamepadGesture,
        kNameConflict,
        kPCMappingConflict,
        kGamepadMappingConflict,
        kPersistenceFailure,
        kInternalError,
        // V3 (acrescentados ao fim; os valores acima não mudam)
        kInvalidSequence,         // passos fora de 2..8, tecla 0/dispositivo errado, estado fora de {1,2,4}, contagem inválida
        kInvalidTriggerCount,     // Down/Up com contagem < 1 ou > 10
        kInvalidTriggerModifier,  // Down/Up com modificador Tap/Gesture, ou 5/6 no modificador
        kInvalidStructSize,       // structSize desconhecido
        kInvalidTimings           // useCustomTimings com tapWindow ou holdDuration < 0,01
    };

    struct ActionUpdateResultV2 {
        uint32_t structSize = sizeof(ActionUpdateResultV2);
        uint32_t success = 0;  // 0 = failure, 1 = success
        ActionUpdateCode code = ActionUpdateCode::kInternalError;
        int32_t requestedActionID = -1;
        int32_t conflictingActionID = -1;
        char message[192]{};
    };
    static_assert(sizeof(ActionUpdateResultV2) == 212);

    struct SequenceStepInfo {
        uint32_t key;    // código unificado (teclado 0-255, mouse +256, gamepad +266)
        int32_t state;   // 1 Tap, 2 Hold, 4 Press
        int32_t count;   // Tap: 1..10; Hold/Press: ignorado (tratado como 1)
    };
    static_assert(sizeof(SequenceStepInfo) == 12);

    struct SequenceInfo {
        uint32_t enabled;                          // 0/1
        uint32_t stepCount;                        // 0..kMaxSequenceSteps
        float stepGap;                             // 0 = janela de toques da ação
        SequenceStepInfo steps[kMaxSequenceSteps];
    };
    static_assert(sizeof(SequenceInfo) == 12 + 12 * 8);

    struct ActionInfoV3 {
        uint32_t structSize = sizeof(ActionInfoV3);
        ActionInfo mapping{};            // valores CRUS (5/6 visíveis; sem projeção)
        SequenceInfo pcSequence{};
        SequenceInfo gamepadSequence{};
    };
    // Medido no build x64 do MSVC (contracts/api-v3.md §2).
    static_assert(sizeof(ActionInfoV3) == 312);

    class IInputManager {
    public:
        virtual ~IInputManager() = default;

        // ====================================================================
        // FUNÇÕES UNIFICADAS (inputType: 0 = Action, 1 = Motion, 2 = Gesture)
        // ====================================================================
        virtual size_t GetInputCount(int inputType) = 0;
        virtual const char* GetInputName(int inputType, int inputID) = 0;
        virtual int CreateInput(int inputType, const char* inputName) = 0;
        virtual bool DeleteInput(int inputType, int inputID) = 0;
        // Adicionando arrays de validação opcionais
        virtual void UpdateListener(int inputType, int inputID, const char* modName, const char* purpose, bool isRegistering, const int* validMainActions = nullptr, int mainCount = 0, const int* validModActions = nullptr, int modCount = 0) = 0;
        virtual size_t GetListenerCount(int inputType, int inputID) = 0;
        virtual const char* GetListenerModName(int inputType, int inputID, size_t index) = 0;

        // ====================================================================
        // FUNÇÕES DE MAPEAMENTO ESPECÍFICO (Mantidas Separadas)
        // ====================================================================
        virtual ActionInfo GetActionInfo(int actionID) = 0;
        virtual bool UpdateActionMapping(int actionID, const ActionInfo& newMapping) = 0;
        virtual MotionInfo GetMotionInfo(int motionID) = 0;
        virtual bool UpdateMotionMapping(int motionID, const MotionInfo& newMapping) = 0;
    };

    // V1 permanece congelada para compatibilidade binaria. Novas funcoes entram
    // somente em interfaces derivadas e sao solicitadas explicitamente.
    class IInputManagerV2 : public IInputManager {
    public:
        virtual uint32_t GetAPIVersion() const = 0;
        virtual ActionUpdateResultV2 UpdateActionMappingV2(
            int actionID,
            const ActionInfo& newMapping) = 0;
    };

    // V3: Down/Up (estados 5/6) e sequências. Métodos acrescentados ao fim
    // da vtable; V1/V2 não mudam.
    class IInputManagerV3 : public IInputManagerV2 {
    public:
        // Preenche `out` com a configuração crua da ação. O chamador define
        // out.structSize antes da chamada. Devolve false se o ID for inválido
        // ou se structSize for desconhecido.
        virtual bool GetActionInfoV3(int actionID, ActionInfoV3& out) = 0;

        // Valida e grava tudo (mapeamento + sequências) de forma atômica:
        // ou aplica e persiste tudo, ou não altera nada.
        virtual ActionUpdateResultV2 UpdateActionMappingV3(
            int actionID,
            const ActionInfoV3& newMapping) = 0;
    };

    inline IInputManager* _API = nullptr;
    inline IInputManagerV2* _APIV2 = nullptr;
    inline IInputManagerV3* _APIV3 = nullptr;

    // ====================================================================
    // MÉTODO 1: SKSE MESSAGING (Assíncrono)
    // ====================================================================
    inline void RequestAPI() {
        auto messaging = SKSE::GetMessagingInterface();
        if (messaging) {
            messaging->Dispatch(kMessage_RequestAPI, nullptr, 0, nullptr);
        }
    }

    inline void ReceiveAPI(SKSE::MessagingInterface::Message* message) {
        if (message->type == kMessage_ProvideAPI && message->data) {
            _API = static_cast<IInputManager*>(message->data);
        }
        else if (message->type == kMessage_ProvideAPIV2 && message->data) {
            _APIV2 = static_cast<IInputManagerV2*>(message->data);
            _API = _APIV2;
        }
        else if (message->type == kMessage_ProvideAPIV3 && message->data) {
            _APIV3 = static_cast<IInputManagerV3*>(message->data);
            _APIV2 = _APIV3;
            _API = _APIV3;
        }
    }

    inline void RequestAPIV3() {
        auto messaging = SKSE::GetMessagingInterface();
        if (messaging) {
            messaging->Dispatch(kMessage_RequestAPIV3, nullptr, 0, nullptr);
        }
    }

    inline void RequestAPIV2() {
        auto messaging = SKSE::GetMessagingInterface();
        if (messaging) {
            messaging->Dispatch(kMessage_RequestAPIV2, nullptr, 0, nullptr);
        }
    }

    // ====================================================================
    // MÉTODO 2: DLL EXPORT DIRECT (Síncrono / Instantâneo)
    // ====================================================================
    inline IInputManager* RequestAPIDirect() {
        // Tenta encontrar a DLL do Input Manager carregada na memória do Skyrim
        HMODULE handle = GetModuleHandleW(L"InputManager.dll");
        if (handle) {
            // Procura a função exportada pelo nome exato
            auto getApiFunc = (void* (*)())GetProcAddress(handle, "GetInputManagerAPI");
            if (getApiFunc) {
                _API = static_cast<IInputManager*>(getApiFunc());
                return _API;
            }
        }
        return nullptr;
    }

    inline IInputManagerV2* RequestAPIDirectV2() {
        HMODULE handle = GetModuleHandleW(L"InputManager.dll");
        if (handle) {
            auto getApiFunc =
                (void* (*)(uint32_t))GetProcAddress(
                    handle,
                    "GetInputManagerAPIEx");
            if (getApiFunc) {
                _APIV2 = static_cast<IInputManagerV2*>(
                    getApiFunc(kAPIVersion2));
                if (_APIV2) {
                    _API = _APIV2;
                }
                return _APIV2;
            }
        }
        return nullptr;
    }

    inline IInputManagerV3* RequestAPIDirectV3() {
        HMODULE handle = GetModuleHandleW(L"InputManager.dll");
        if (handle) {
            auto getApiFunc =
                (void* (*)(uint32_t))GetProcAddress(
                    handle,
                    "GetInputManagerAPIEx");
            if (getApiFunc) {
                _APIV3 = static_cast<IInputManagerV3*>(
                    getApiFunc(kAPIVersion3));
                if (_APIV3) {
                    _APIV2 = _APIV3;
                    _API = _APIV3;
                }
                return _APIV3;
            }
        }
        return nullptr;
    }
}
