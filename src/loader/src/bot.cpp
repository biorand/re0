// Loader bot channel (issue #95): named pipe server, SEH-guarded per-frame snapshot capture,
// unfocused DirectInput/XInput injection, and test-setup debug action queue.
//
// Security gate: EVERYTHING in this file stays completely dormant unless <game>\biorand-debug.ini
// (or the file BIORAND_DEBUG_INI names) sets bot=1. That file is never read from a mod (mods\ or its
// cache), so no seed zip or other mod can turn the bot channel on. Optional speed multiplier (bot_speed) defaults to off (1.0x).
//
// Game addresses verified statically against the Jan 28 2025 Steam build (base 0x400000).

#include "bot_format.h"
#include "guard.h"
#include "hook.h"
#include "loader.h"
#include "log.h"

#include <windows.h>
#include <sddl.h>
#include <xinput.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace
{
    using namespace biorand::bot;

    // --- Game addresses (Jan 28 2025 build) -----------------------------------------------------

    constexpr uintptr_t kGameToolMoveSlot = 0xCB4CB4 + 0x24;    // sGameTool::move vtable slot (0x67CF09)
    constexpr uintptr_t kGameKeyboardMoveSlot = 0xCE45E8 + 0x18; // sGameKeyboard::move vtable slot
    constexpr uintptr_t kGameKeyboardMove = 0x5F5CF0;

    constexpr uintptr_t kApp = 0xE2D82C;         // sApp*
    constexpr size_t kAppRunInBg = 0x20;         // u8: 0 = pause loop when unfocused (0x755D94)
    constexpr size_t kAppFocused = 0x2551;       // u8: checked by sKeyboard::move (0x807A76)

    constexpr uintptr_t kMain = 0xE2D904;        // sMain*
    constexpr size_t kMainPaused = 0x64;         // u8
    constexpr size_t kMainGlobalSpeed = 0x74;    // f32 multiplied into mDeltaTime (0x75A1DB)

    constexpr uintptr_t kPadManager = 0xE2D7C8;  // sPad*
    constexpr size_t kPadSlot0DeviceType = 0x43; // u8: 0=none, 2=DI, 4=XInput
    constexpr size_t kPadSlot0LastHotplugMs = 0xB8C; // i32 throttle timer in 0x753EF0

    constexpr uintptr_t kArea = 0xE2D8C0;        // sArea*
    constexpr size_t kAreaCount = 0x3824;        // u32 active stack depth (0..8)
    constexpr size_t kAreaArray = 0x382C;        // cArea* mAreas[8] inline pointers (not void**)
    constexpr size_t kAreaMaxStack = 8;
    constexpr size_t kAreaChangeAreaSlot = 0x28 / sizeof(void*);
    constexpr uintptr_t kAreaGameStartDti = 0xDCBFE4; // aInGameStart DTI

    constexpr uintptr_t kAreaVtStartup = 0xCB5D20;
    constexpr uintptr_t kAreaVtLogo = 0xCB5BC4;
    constexpr uintptr_t kAreaVtTitle = 0xCB5DA0;
    constexpr uintptr_t kAreaVtInGameStart = 0xCB5A68;
    constexpr uintptr_t kAreaVtGame = 0xCB5968;
    constexpr uintptr_t kAreaVtResult = 0xCB5C54;
    constexpr uintptr_t kAreaVtCredit = 0xCB58D0;
    constexpr uintptr_t kAreaVtStaffRoll = 0xCB5CCC;
    constexpr uintptr_t kAreaVtLeechStartup = 0xCB5AB8;
    constexpr uintptr_t kAreaVtLeechTitle = 0xCB5B14;

    constexpr uintptr_t kRoomControl = 0xDCBEB4; // sRoomControl*
    constexpr size_t kRoomControlPhase = 0xCC;
    constexpr size_t kRoomControlPending = 0xD0;
    constexpr size_t kRoomControlLoadedRoom = 0x114;

    constexpr int kPhaseDoorLoad = 4;
    constexpr int kPhaseSubScreen = 5;
    constexpr int kPhaseUpCut = 7;
    constexpr int kPhaseChange = 9;
    constexpr int kPhaseEventDemo = 10;
    constexpr int kPhaseMap = 11;
    constexpr int kPhaseMovie = 12;
    constexpr int kPhaseEvent = 13;
    constexpr int kPhaseDead = 14;

    constexpr size_t kRoomPhaseMainState = 0x08;
    constexpr int kRoomPhaseMainPlaying = 2;

    constexpr uintptr_t kDoorLoad = 0xDCBEB8;    // sDoorLoad*
    constexpr size_t kDoorLoadEntry = 0x24;

    constexpr uintptr_t kSceneInfo = 0xDCBF40;   // sSceneInfo*
    constexpr size_t kSceneInfoActive = 0x20;    // cScene*
    constexpr size_t kSceneBaseRoom = 0x08;
    constexpr size_t kSceneRoom = 0x0C;
    constexpr size_t kSceneCameraCut = 0x10;

    constexpr uintptr_t kPlayerManager = 0xDCBF3C; // sPlayer*
    constexpr size_t kPlayerControlled = 0x2C;
    constexpr size_t kPlayerPartner = 0x3C;
    constexpr size_t kPlayerTeamMode = 0x40;
    constexpr uintptr_t kPlayerSwapFn = 0x4ECC30;    // __thiscall(sPlayer*, int mode), ret 4
    constexpr uintptr_t kPlayerSetTeamFn = 0x4ECDF0; // __thiscall(sPlayer*, u8 follow), ret 4

    constexpr uintptr_t kRebeccaVtMain = 0xCCFD10;
    constexpr uintptr_t kRebeccaVtDemo = 0xCCF900;
    constexpr uintptr_t kBillyVtMain = 0xCCF5A0;
    constexpr uintptr_t kBillyVtDemo = 0xCCFA50;
    constexpr int32_t kRebeccaMaxHp = 150;
    constexpr int32_t kBillyMaxHp = 250;

    constexpr size_t kUnitPos = 0x40;            // float[3]
    constexpr size_t kUnitQuat = 0x50;           // float[4] (x, y, z, w)
    constexpr size_t kUnitArrangeSlot = 0xFF0;
    constexpr size_t kUnitScene = 0xFF4;         // cScene*
    constexpr size_t kUnitHealth = 0x1030;
    constexpr size_t kUnitFlags = 0x68C4;
    constexpr size_t kEnemyState = 0x67C8;
    constexpr uint32_t kUnitFlagPoisoned = 0x0001;
    constexpr uint32_t kUnitFlagInvincible = 0x4000;
    constexpr uintptr_t kUnitSetYawFn = 0x71AC90; // __thiscall(cUnit*, float yawRad), ret 4

    constexpr uintptr_t kItemManager = 0xDCBF44;  // sItem*
    constexpr size_t kBagOffsets[2] = {0x20, 0x60};
    constexpr size_t kBagOwnerChar = 0x00;
    constexpr size_t kBagSlotsOffset = 0x04;
    constexpr size_t kBagPersonalId = 0x34;
    constexpr size_t kBagPersonalCount = 0x38;
    constexpr size_t kBagEquippedSlot = 0x3C;
    constexpr uintptr_t kBagAddItemFn = 0x4DB4C0;   // int __thiscall(bag*, int id, int count), ret 8
    constexpr uintptr_t kBagEquipSlotFn = 0x4DB2F0; // void __thiscall(bag*, int slot), ret 4
    constexpr uintptr_t kTwoSlotItems = 0xCE20C8;   // u32[8]
    constexpr int kTwoSlotItemCount = 8;
    constexpr int32_t kFillerItem = 180;

    constexpr uintptr_t kFlagManager = 0xDCC014;  // sFlag*
    constexpr size_t kFlagBitsOffset = 0x20;
    constexpr uintptr_t kFlagSetFn = 0x59BD50;    // void __thiscall(sFlag*, u32 id, u32 val), ret 8

    constexpr uintptr_t kArrange = 0xDCC010;      // sArrange*
    constexpr int kArrangeSlots = 0x4E8;
    constexpr size_t kArrangeNodes = 0x28;
    constexpr size_t kArrangeNodeSize = 0x5C;

    constexpr uintptr_t kGameChara = 0xDCC0D0;    // sGameChara*
    constexpr size_t kGameCharaUnits = 0x2C;
    constexpr size_t kGameCharaStride = 0x10;
    constexpr int kGameCharaCount = 0x5A;         // 90

    constexpr uintptr_t kItemPut = 0xDCE0A8;      // sItemPut*
    constexpr size_t kItemPutSlots = 0x20;
    constexpr size_t kItemPutStride = 0x24;
    constexpr int kItemPutCount = 0x1C;           // 28
    constexpr uintptr_t kItemVtable = 0xCC7CE0;

    constexpr uintptr_t kGuiMessage = 0xE2DAA4;   // sGUIMessage*
    constexpr size_t kGuiInGameMessage = 0x3B0;   // uGUIInGameMessage*
    constexpr size_t kMsgChoiceType = 0x278;
    constexpr size_t kMsgRequestChoice = 0x27C;
    constexpr size_t kMsgPhase = 0x284;
    constexpr size_t kMsgChoiceCount = 0x298;
    constexpr size_t kMsgChoiceCursor = 0x2A0;
    constexpr size_t kMsgVisible = 0x2AC;
    constexpr size_t kMsgObj = 0x2C0;             // cGUIObjMessageGame*
    constexpr size_t kMsgObjGroup = 0x184;
    constexpr size_t kMsgObjId = 0x188;

    constexpr uintptr_t kSubMenu = 0xDCEBD0;      // sSubMenu*
    constexpr size_t kSubMenuMode = 0x2C;
    constexpr size_t kSubMenuFile = 0x5C;         // uGUIFile*
    constexpr size_t kGuiFileFlags = 0x0C;
    constexpr uint32_t kGuiFileOpenMask = 0xC00;
    constexpr size_t kSubMenuUi = 0x60;           // uGUISubMenu*
    constexpr size_t kSubMenuCursor = 0x2B4;
    constexpr size_t kSubMenuPartnerCursor = 0x2B8;
    constexpr size_t kSubMenuOnPersonal = 0x2C8;
    constexpr size_t kSubMenuPartnerPersonal = 0x2C9;

    constexpr uintptr_t kFade = 0xDCBEA4;         // sFade*
    constexpr size_t kFadeUi = 0x20;              // uGUIFade*
    constexpr size_t kFadeColor = 0x274;
    constexpr size_t kFadeDone = 0x280;

    constexpr uintptr_t kEventDemo = 0xDCBE98;    // sEventDemo*
    constexpr size_t kEventDemoFlags = 0x38;
    constexpr uint32_t kEventDemoSkippable = 0x8;

    constexpr uintptr_t kSaveManager = 0xDCC018;  // sSaveManager*
    constexpr size_t kSaveManagerObj = 0x20;      // cSaveManager*
    constexpr size_t kSaveOp = 0x04;
    constexpr size_t kSaveBusy = 0x08;
    constexpr size_t kSaveResult = 0x0C;
    constexpr size_t kSaveSlotOffset = 0x24;
    constexpr size_t kSavePointOffset = 0x28;
    constexpr uintptr_t kSaveRequestFn = 0x613CB0; // bool __thiscall(sSaveManager*, i32 slot, i32 mode), ret 8
    constexpr uintptr_t kLoadRequestFn = 0x613CC0; // bool __thiscall(sSaveManager*, i32 slot, i32 mode), ret 8

    constexpr uintptr_t kGameState = 0xDCBE9C;     // sGameState*
    constexpr uintptr_t kGameStateSetModeFn = 0xA891F0; // void __thiscall(sGameState*, i32 mode), ret 4
    // Difficulty 0/1/2: the title's difficulty menu (handler 0x5EC810, writes at 0x5EC9ED/0x5ECA20/0x5ECA53)
    // stores its cursor through 0x4024C0 (*0xDCBE9C) -> 0x59CEC0 (+0x2C) -> [+8]; the enemy tables read it
    // the same way (0x4CA889).
    constexpr size_t kGameStateDifficulty = 0x34;
    // void __thiscall(sGameState*, bool), ret 4: sGameState+0x60 = arg != 0. The title's New Game confirm
    // calls it with 0 (0x5ED203), the Extras start with 1 (0x5ED9CE), Load Game with record[+0x08] != 0.
    constexpr uintptr_t kGameStateSetFlag60Fn = 0x59D530;
    constexpr int kGameStateModeNewGame = 0; // setMode(0) at 0x5ED22F, the title's New Game confirm

    // Title GUI (uGUITitle). aTitle's init (aTitle vtable +0x18 = 0x4082E0) allocates 0x370 bytes, constructs
    // it (0x5EA530, which writes this vtable) and stores it at aTitle+0x38; aTitle::move (0x4085C0) reads
    // its state there too.
    constexpr size_t kAreaTitleGui = 0x38;
    constexpr uintptr_t kTitleGuiVtable = 0xCE2A08;
    // State 0..0x3A: switch at 0x5EBB2B (jmp [eax*4+0x5EBD18]) in uGUITitle vtable +0x20 (0x5EBAD0).
    constexpr size_t kTitleGuiState = 0x27C;
    // Main menu cursor: state 0x20 (0x5ED690) switches on it at 0x5ED8A0 (0 New Game, 1 Load Game,
    // 2 Options, 3 Extras, 4 Exit).
    constexpr size_t kTitleGuiMainCursor = 0x288;
    // Difficulty cursor: state 0x22 (0x5EC810) reads it at 0x5EC9BA (0 Easy, 1 Normal, 2 Hard).
    constexpr size_t kTitleGuiDifficultyCursor = 0x2A0;
    // Start Game / Quit list (state 0x07, 0x5ECEC0): 0x5ECF62 `mov ecx,[edi+0x300]; call 0x87D640`.
    // Selected item id = 0x87D640(list) = **(*(list+0xEC)+0x94). Up/Down toggle it between 0xF4245 and 0xF4246
    // (0x5ECF73..0x5ECF84); confirm (0x5ED00F) goes on to the notice for 0xF4245 = Start Game and calls sMain
    // 0x759460 (quit) for anything else, so 0xF4246 = Quit.
    constexpr size_t kTitleGuiPressStartList = 0x300;
    constexpr size_t kGuiListCurrent = 0xEC;
    constexpr size_t kGuiListCurrentItem = 0x94;
    constexpr int32_t kTitleItemStartGame = 0xF4245;
    constexpr int32_t kTitleItemQuit = 0xF4246;

    // DirectInput buffered object layout (DX3 = 16 bytes, DX8 = 20 bytes on x86).
    struct DiObjectDataHeader
    {
        DWORD dwOfs;
        DWORD dwData;
        DWORD dwTimeStamp;
        DWORD dwSequence;
    };
    constexpr DWORD kDigddPeek = 1;
    constexpr DWORD kDiSeqWrapMod = 0x7FFFFFFF;

    using VoidThisFn = void(__thiscall*)(void* self);
    using ChangeAreaFn = void(__thiscall*)(void* sArea, const void* dti);
    using SwapPlayerFn = void(__thiscall*)(void* sPlayer, int mode);
    using SetTeamModeFn = void(__thiscall*)(void* sPlayer, uint8_t follow);
    using SetYawFn = void(__thiscall*)(void* unit, float yawRad);
    using BagAddItemFn = int(__thiscall*)(void* bag, int id, int count);
    using BagEquipSlotFn = void(__thiscall*)(void* bag, int slot);
    using FlagSetFn = void(__thiscall*)(void* sFlag, uint32_t flagId, uint32_t value);
    using SaveReqFn = uint8_t(__thiscall*)(void* sSaveManager, int slot, int mode);
    using GameStateSetModeFn = void(__thiscall*)(void* sGameState, int mode);
    using GameStateSetFlag60Fn = void(__thiscall*)(void* sGameState, int value);

    // --- State ----------------------------------------------------------------------------------

    bool s_installed;
    volatile LONG s_stopRequested;
    HANDLE s_stopEvent;
    HANDLE s_pipeThread;

    VoidThisFn s_realGameToolMove;
    VoidThisFn s_realGameKeyboardMove;

    CRITICAL_SECTION s_lock;
    CONDITION_VARIABLE s_frameCv;

    Snapshot s_latestSnapshot;
    uint32_t s_frameNumber;
    bool s_publishedInRoomThisFrame;
    int32_t s_lastTransitionRoom = -1;
    int32_t s_lastTransitionEntry = -1;
    int32_t s_lastRoomPhaseState = -1;

    // App background keep-alive state.
    bool s_clientConnected;
    bool s_savedAppBgValid;
    uint8_t s_savedAppBg;

    // Input injection state.
    InputCommand s_input;
    uint32_t s_inputTtlRemaining;
    bool s_virtualPadActive;
    uint8_t s_prevKeys[256];
    DWORD s_diSequence = 1;
    XINPUT_GAMEPAD s_prevGamepad;
    DWORD s_xinputPacket = 1;

    // Debug action queue & state.
    struct QueuedAction
    {
        uint32_t actionId;
        DebugAction action;
    };
    std::vector<QueuedAction> s_actionQueue;
    uint32_t s_nextActionId = 1;
    bool s_pendingLoadTransition;
    bool s_newGameQueued;                      // a NewGame is queued and not yet run (s_lock)
    NewGameResult s_newGameResult = NewGameResult::None; // reported in TitleInfo (s_lock)
    // An area change this channel requested (NewGame, or a LoadSlot from the title) that no snapshot has shown
    // yet: aTitle stays on the stack until it lands, and a second setMode/changeArea would override the first.
    // Cleared when a snapshot is outside the title, or after kAreaChangeTimeoutMs. (s_lock)
    bool s_areaChangeInFlight;
    ULONGLONG s_areaChangeMs;
    constexpr ULONGLONG kAreaChangeTimeoutMs = 10000;
    bool s_skipTapActive; // s_input holds SkipMovie's Esc tap (s_lock)
    ULONGLONG s_loadRequestedMs;
    float s_speedMultiplier = 1.0f;

    // --- Helpers --------------------------------------------------------------------------------

    template <typename T>
    T SafeReadPtr(uintptr_t addr)
    {
        return *reinterpret_cast<const T*>(addr);
    }

    template <typename T>
    T ReadField(const void* base, size_t offset)
    {
        return *reinterpret_cast<const T*>(static_cast<const uint8_t*>(base) + offset);
    }

    template <typename T>
    void WriteField(void* base, size_t offset, T value)
    {
        *reinterpret_cast<T*>(static_cast<uint8_t*>(base) + offset) = value;
    }

    int IdentifyPlayerCharId(const void* unit, int32_t& outMaxHp)
    {
        if (unit == nullptr)
        {
            outMaxHp = 0;
            return -1;
        }
        uintptr_t vt = ReadField<uintptr_t>(unit, 0);
        if (vt == kRebeccaVtMain || vt == kRebeccaVtDemo)
        {
            outMaxHp = kRebeccaMaxHp;
            return 0;
        }
        if (vt == kBillyVtMain || vt == kBillyVtDemo)
        {
            outMaxHp = kBillyMaxHp;
            return 1;
        }
        outMaxHp = 0;
        return -1;
    }

    GameArea IdentifyGameArea(const void* sArea)
    {
        if (sArea == nullptr)
            return GameArea::Unknown;
        uint32_t count = ReadField<uint32_t>(sArea, kAreaCount);
        if (count == 0 || count > kAreaMaxStack)
            return GameArea::Unknown;
        for (int i = static_cast<int>(count) - 1; i >= 0; i--)
        {
            const void* area = ReadField<const void*>(sArea, kAreaArray + static_cast<size_t>(i) * sizeof(void*));
            if (area == nullptr)
                continue;
            uintptr_t vt = ReadField<uintptr_t>(area, 0);
            switch (vt)
            {
            case kAreaVtStartup:
                return GameArea::Startup;
            case kAreaVtLogo:
                return GameArea::Logo;
            case kAreaVtTitle:
                return GameArea::Title;
            case kAreaVtInGameStart:
                return GameArea::InGameStart;
            case kAreaVtGame:
                return GameArea::Game;
            case kAreaVtResult:
                return GameArea::Result;
            case kAreaVtCredit:
                return GameArea::Credit;
            case kAreaVtStaffRoll:
                return GameArea::StaffRoll;
            case kAreaVtLeechStartup:
                return GameArea::LeechHunterStartup;
            case kAreaVtLeechTitle:
                return GameArea::LeechHunterTitle;
            default:
                break;
            }
        }
        return GameArea::Unknown;
    }

    const uint8_t* FindAreaByVtable(const void* sArea, uintptr_t vtable)
    {
        if (sArea == nullptr)
            return nullptr;
        uint32_t count = ReadField<uint32_t>(sArea, kAreaCount);
        if (count == 0 || count > kAreaMaxStack)
            return nullptr;
        for (uint32_t i = 0; i < count; i++)
        {
            auto area = ReadField<const uint8_t*>(sArea, kAreaArray + static_cast<size_t>(i) * sizeof(void*));
            if (area != nullptr && ReadField<uintptr_t>(area, 0) == vtable)
                return area;
        }
        return nullptr;
    }

    // The uGUITitle of the aTitle area on the area stack, or nullptr. Callers are SEH-guarded.
    const uint8_t* FindTitleGui(const void* sArea)
    {
        const uint8_t* title = FindAreaByVtable(sArea, kAreaVtTitle);
        if (title == nullptr)
            return nullptr;
        auto gui = ReadField<const uint8_t*>(title, kAreaTitleGui);
        if (gui == nullptr || ReadField<uintptr_t>(gui, 0) != kTitleGuiVtable)
            return nullptr;
        return gui;
    }

    // 0 = Start Game, 1 = Quit, -1 = list missing or another item.
    int32_t ReadPressStartCursor(const uint8_t* gui)
    {
        auto list = ReadField<const uint8_t*>(gui, kTitleGuiPressStartList);
        auto current = list != nullptr ? ReadField<const uint8_t*>(list, kGuiListCurrent) : nullptr;
        auto item = current != nullptr ? ReadField<const int32_t*>(current, kGuiListCurrentItem) : nullptr;
        if (item == nullptr)
            return -1;
        if (*item == kTitleItemStartGame)
            return 0;
        if (*item == kTitleItemQuit)
            return 1;
        return -1;
    }

    // Fills snap->title in its own guard, so a bad title read leaves the rest of the snapshot intact.
    void CaptureTitleGuarded(Snapshot* snap, NewGameResult newGameResult)
    {
        TitleInfo& t = snap->title;
        t.screen = static_cast<int32_t>(TitleScreen::None);
        t.state = -1;
        t.cursor = -1;
        t.difficulty = -1;
        t.newGameResult = static_cast<uint8_t>(newGameResult);
        TitleInfo captured = t;
        bool ok = biorand::Guarded([&]
        {
            auto gameState = SafeReadPtr<const uint8_t*>(kGameState);
            if (gameState != nullptr)
                captured.difficulty = ReadField<int32_t>(gameState, kGameStateDifficulty);
            const uint8_t* gui = FindTitleGui(SafeReadPtr<const void*>(kArea));
            if (gui == nullptr)
                return;
            captured.state = ReadField<int32_t>(gui, kTitleGuiState);
            auto screen = ClassifyTitleState(captured.state);
            captured.screen = static_cast<int32_t>(screen);
            if (captured.state == kTitleStatePressStartInput)
                captured.cursor = ReadPressStartCursor(gui);
            else if (screen == TitleScreen::MainMenu)
                captured.cursor = ReadField<int32_t>(gui, kTitleGuiMainCursor);
            else if (screen == TitleScreen::Difficulty)
                captured.cursor = ReadField<int32_t>(gui, kTitleGuiDifficultyCursor);
        });
        if (ok)
            t = captured;
    }

    float QuatToYaw(const uint8_t* unit)
    {
        float qy = ReadField<float>(unit, kUnitQuat + 4);
        float qw = ReadField<float>(unit, kUnitQuat + 12);
        return 2.0f * std::atan2(qy, qw);
    }

    int StageIndexForRoom(int room)
    {
        if (room < 0)
            return -1;
        int stages = biorand::StageCount();
        for (int s = stages - 1; s >= 0; s--)
        {
            int first = 0, end = 0;
            biorand::StageRooms(s, first, end);
            if (room >= first && room < end)
                return s;
        }
        return -1;
    }

    bool IsTwoSlotItem(int32_t id)
    {
        auto ids = reinterpret_cast<const uint32_t*>(kTwoSlotItems);
        for (int i = 0; i < kTwoSlotItemCount; i++)
            if (ids[i] == static_cast<uint32_t>(id))
                return true;
        return false;
    }

    // --- POD-only SEH Snapshot Capture ----------------------------------------------------------

    void FillPlayerUnit(const uint8_t* unit, uint8_t controlled, bool globalInvincible, PlayerUnit& out)
    {
        if (unit == nullptr)
            return;
        int32_t maxHp = 0;
        int charId = IdentifyPlayerCharId(unit, maxHp);
        out.present = 1;
        out.controlled = controlled;
        out.charId = charId;
        out.hp = ReadField<int32_t>(unit, kUnitHealth);
        out.maxHp = maxHp;
        out.arrangeSlot = ReadField<int32_t>(unit, kUnitArrangeSlot);
        out.unitFlags = ReadField<uint32_t>(unit, kUnitFlags);
        out.poisoned = (out.unitFlags & kUnitFlagPoisoned) != 0 ? 1 : 0;
        out.dying = (out.hp > 0 && maxHp > 0 && out.hp * 4 <= maxHp) ? 1 : 0;
        out.statusMask = ((out.unitFlags & kUnitFlagInvincible) != 0 || globalInvincible) ? kUnitStatusInvincible : 0;
        out.posX = ReadField<float>(unit, kUnitPos + 0);
        out.posY = ReadField<float>(unit, kUnitPos + 4);
        out.posZ = ReadField<float>(unit, kUnitPos + 8);
        out.yaw = QuatToYaw(unit);

        auto unitScene = ReadField<const uint8_t*>(unit, kUnitScene);
        if (unitScene != nullptr)
        {
            out.roomId = ReadField<int32_t>(unitScene, kSceneRoom);
            out.cameraCut = ReadField<int32_t>(unitScene, kSceneCameraCut);
        }
        else
        {
            out.roomId = -1;
            out.cameraCut = -1;
        }
    }

    void FillBag(const uint8_t* sItem, int charIndex, BagState& out)
    {
        out.ownerCharId = charIndex;
        out.equippedSlot = -1;
        if (sItem == nullptr)
            return;
        const uint8_t* bag = sItem + kBagOffsets[charIndex];
        out.valid = 1;
        out.ownerCharId = ReadField<int32_t>(bag, kBagOwnerChar);
        for (size_t i = 0; i < kBagSlotCount; i++)
        {
            out.slots[i].itemId = ReadField<int32_t>(bag, kBagSlotsOffset + i * 8 + 0);
            out.slots[i].count = ReadField<int32_t>(bag, kBagSlotsOffset + i * 8 + 4);
        }
        out.personalId = ReadField<int32_t>(bag, kBagPersonalId);
        out.personalCount = ReadField<int32_t>(bag, kBagPersonalCount);
        out.equippedSlot = ReadField<int32_t>(bag, kBagEquippedSlot);
    }

    bool CaptureSnapshotGuarded(Snapshot* snap, uint32_t frameNumber, uint32_t sourceFlag, int32_t roomPhaseState,
                            bool globalInvincible, int32_t transitionRoom, int32_t transitionEntry,
                            bool speedEnabled, float speedMultiplier, uint32_t inputTtl, bool inputActive)
    {
        std::memset(snap, 0, sizeof(*snap));
        snap->version = kProtocolVersion;
        snap->frameNumber = frameNumber;
        snap->tickMs = GetTickCount();
        snap->snapshotFlags = sourceFlag | (globalInvincible ? kSnapshotInvincible : 0) |
                              (speedEnabled ? kSnapshotSpeedEnabled : 0) |
                              (inputActive ? kSnapshotInputActive : 0);
        snap->gamePhase = -1;
        snap->roomPhaseState = roomPhaseState;
        snap->pendingPhase = -1;
        snap->stageIndex = -1;
        snap->roomId = -1;
        snap->loadedRoomId = -1;
        snap->entryIndex = -1;
        snap->cameraCut = -1;
        snap->controlledChar = -1;
        snap->teamMode = -1;
        snap->speedMultiplier = speedEnabled ? speedMultiplier : 1.0f;
        snap->inputTtlRemaining = inputTtl;
        snap->baseRoomId = -1;
        snap->units[0].charId = 0;
        snap->units[0].roomId = -1;
        snap->units[0].cameraCut = -1;
        snap->units[1].charId = 1;
        snap->units[1].roomId = -1;
        snap->units[1].cameraCut = -1;
        snap->bags[0].ownerCharId = 0;
        snap->bags[0].equippedSlot = -1;
        snap->bags[1].ownerCharId = 1;
        snap->bags[1].equippedSlot = -1;
        snap->ui.subMenuMode = -1;
        snap->ui.saveSlot = -1;

        return biorand::GuardedOr(false, [&]
        {
            auto sMain = SafeReadPtr<const uint8_t*>(kMain);
            if (sMain != nullptr && ReadField<uint8_t>(sMain, kMainPaused) != 0)
                snap->snapshotFlags |= kSnapshotPaused;

            auto sArea = SafeReadPtr<const void*>(kArea);
            snap->gameArea = static_cast<int32_t>(IdentifyGameArea(sArea));
            if (snap->gameArea == static_cast<int32_t>(GameArea::Game))
                snap->snapshotFlags |= kSnapshotInGameArea;

            auto roomControl = SafeReadPtr<const uint8_t*>(kRoomControl);
            if (roomControl != nullptr)
            {
                snap->gamePhase = ReadField<int32_t>(roomControl, kRoomControlPhase);
                snap->pendingPhase = ReadField<int32_t>(roomControl, kRoomControlPending);
                snap->loadedRoomId = ReadField<int32_t>(roomControl, kRoomControlLoadedRoom);
                if (snap->gamePhase == 1 && roomPhaseState == kRoomPhaseMainPlaying && snap->pendingPhase == -1)
                    snap->snapshotFlags |= kSnapshotRoomPlayable;
                if (snap->gamePhase == kPhaseDoorLoad || snap->gamePhase == kPhaseChange ||
                    snap->pendingPhase == kPhaseDoorLoad || snap->pendingPhase == kPhaseChange)
                    snap->snapshotFlags |= kSnapshotRoomLoading;
            }

            auto sceneInfo = SafeReadPtr<const uint8_t*>(kSceneInfo);
            const uint8_t* activeScene = sceneInfo != nullptr ? ReadField<const uint8_t*>(sceneInfo, kSceneInfoActive) : nullptr;
            if (activeScene != nullptr)
            {
                snap->baseRoomId = ReadField<int32_t>(activeScene, kSceneBaseRoom);
                snap->roomId = ReadField<int32_t>(activeScene, kSceneRoom);
                snap->cameraCut = ReadField<int32_t>(activeScene, kSceneCameraCut);
            }
            if (snap->roomId < 0)
                snap->roomId = snap->loadedRoomId;

            if (snap->roomId >= 0)
            {
                snap->stageIndex = StageIndexForRoom(snap->roomId);
                char codeBuf[16] = {};
                biorand::FormatRoomCode(snap->roomId, codeBuf);
                std::memcpy(snap->sceneCode, codeBuf, sizeof(snap->sceneCode) - 1);
                snap->sceneCode[sizeof(snap->sceneCode) - 1] = '\0';
            }

            if (transitionEntry >= 0 && (transitionRoom < 0 || transitionRoom == snap->baseRoomId ||
                                          biorand::ResolveRoomVariant(transitionRoom) == snap->roomId))
            {
                snap->entryIndex = transitionEntry;
            }
            else
            {
                auto doorLoad = SafeReadPtr<const uint8_t*>(kDoorLoad);
                if (doorLoad != nullptr)
                    snap->entryIndex = ReadField<int32_t>(doorLoad, kDoorLoadEntry);
            }

            // Players
            auto players = SafeReadPtr<const uint8_t*>(kPlayerManager);
            if (players != nullptr)
            {
                snap->teamMode = ReadField<uint8_t>(players, kPlayerTeamMode);
                auto ctrl = ReadField<const uint8_t*>(players, kPlayerControlled);
                auto partner = ReadField<const uint8_t*>(players, kPlayerPartner);

                int32_t dummyMax = 0;
                int ctrlId = IdentifyPlayerCharId(ctrl, dummyMax);
                int partnerId = IdentifyPlayerCharId(partner, dummyMax);
                snap->controlledChar = ctrlId;
                if (ctrlId == 0 || ctrlId == 1)
                    FillPlayerUnit(ctrl, 1, globalInvincible, snap->units[ctrlId]);
                if ((partnerId == 0 || partnerId == 1) && partnerId != ctrlId)
                    FillPlayerUnit(partner, 0, globalInvincible, snap->units[partnerId]);
            }

            // Bags
            auto sItem = SafeReadPtr<const uint8_t*>(kItemManager);
            FillBag(sItem, 0, snap->bags[0]);
            FillBag(sItem, 1, snap->bags[1]);

            // Flags (sFlag+0x20 -> 0x11C bytes = 71 dwords)
            auto sFlag = SafeReadPtr<const uint8_t*>(kFlagManager);
            if (sFlag != nullptr)
                std::memcpy(snap->flagWords, sFlag + kFlagBitsOffset, kFlagWordCount * sizeof(uint32_t));

            // Live sGameChara units
            auto arrange = SafeReadPtr<const uint8_t*>(kArrange);
            auto chara = SafeReadPtr<const uint8_t*>(kGameChara);
            if (chara != nullptr)
            {
                for (int u = 0; u < kGameCharaCount && snap->charaCount < kMaxCharaUnits; u++)
                {
                    auto unit = ReadField<const uint8_t*>(chara, kGameCharaUnits + u * kGameCharaStride);
                    if (unit == nullptr)
                        continue;

                    CharaUnit& cu = snap->charas[snap->charaCount++];
                    cu.slotIndex = static_cast<int16_t>(u);
                    cu.valid = 1;
                    int32_t maxHp = 0;
                    int playerId = IdentifyPlayerCharId(unit, maxHp);
                    int32_t arrSlot = ReadField<int32_t>(unit, kUnitArrangeSlot);
                    uint32_t arrType = 0;
                    if (arrange != nullptr && arrSlot >= 0 && arrSlot < kArrangeSlots)
                        arrType = ReadField<uint32_t>(arrange + kArrangeNodes + arrSlot * kArrangeNodeSize, 0x0C);

                    if (playerId >= 0)
                    {
                        cu.isPlayer = 1;
                        cu.charId = playerId;
                        cu.state = -1;
                    }
                    else
                    {
                        cu.isPlayer = 0;
                        cu.charId = static_cast<int32_t>(arrType);
                        bool isEnemy = arrType >= 0x10 && arrType <= 0x6F && arrType != 0x3B;
                        cu.state = isEnemy ? ReadField<int32_t>(unit, kEnemyState) : -1;
                    }
                    cu.hp = ReadField<int32_t>(unit, kUnitHealth);
                    cu.posX = ReadField<float>(unit, kUnitPos + 0);
                    cu.posY = ReadField<float>(unit, kUnitPos + 4);
                    cu.posZ = ReadField<float>(unit, kUnitPos + 8);
                    cu.yaw = QuatToYaw(unit);
                    cu.flags = ReadField<uint32_t>(unit, kUnitFlags);
                }
            }

            // Pickups / floor-dropped items in sItemPut
            auto itemPut = SafeReadPtr<const uint8_t*>(kItemPut);
            if (itemPut != nullptr)
            {
                for (int s = 0; s < kItemPutCount && snap->pickupCount < kMaxPickups; s++)
                {
                    const uint8_t* slot = itemPut + kItemPutSlots + static_cast<size_t>(s) * kItemPutStride;
                    uint32_t active = ReadField<uint32_t>(slot, 0x00);
                    int32_t itemId = ReadField<int32_t>(slot, 0x08);
                    if (active == 0 && itemId <= 0)
                        continue;

                    PickupItem& pi = snap->pickups[snap->pickupCount++];
                    pi.slotIndex = static_cast<int16_t>(s);
                    pi.valid = 1;
                    pi.putFlags = ReadField<uint32_t>(slot, 0x04);
                    pi.itemId = itemId;
                    pi.amount = ReadField<int32_t>(slot, 0x0C);
                    pi.roomId = ReadField<int32_t>(slot, 0x14);
                    pi.cameraCut = ReadField<int32_t>(slot, 0x18);
                    auto uItem = ReadField<const uint8_t*>(slot, 0x10);
                    if (uItem != nullptr && ReadField<uintptr_t>(uItem, 0) == kItemVtable)
                    {
                        pi.hasWorldPos = 1;
                        pi.posX = ReadField<float>(uItem, kUnitPos + 0);
                        pi.posY = ReadField<float>(uItem, kUnitPos + 4);
                        pi.posZ = ReadField<float>(uItem, kUnitPos + 8);
                    }
                }
            }

            // UI state
            auto guiMsg = SafeReadPtr<const uint8_t*>(kGuiMessage);
            if (guiMsg != nullptr)
            {
                auto uiMsg = ReadField<const uint8_t*>(guiMsg, kGuiInGameMessage);
                if (uiMsg != nullptr)
                {
                    snap->ui.choiceType = ReadField<int32_t>(uiMsg, kMsgChoiceType);
                    snap->ui.requestChoice = ReadField<int32_t>(uiMsg, kMsgRequestChoice) != 0 ? 1 : 0;
                    snap->ui.messagePhase = ReadField<int32_t>(uiMsg, kMsgPhase);
                    snap->ui.choiceCount = ReadField<int32_t>(uiMsg, kMsgChoiceCount);
                    snap->ui.choiceCursor = ReadField<int32_t>(uiMsg, kMsgChoiceCursor);
                    snap->ui.messageVisible = ReadField<uint8_t>(uiMsg, kMsgVisible);
                    auto msgObj = ReadField<const uint8_t*>(uiMsg, kMsgObj);
                    if (msgObj != nullptr)
                    {
                        snap->ui.messageGroup = ReadField<int32_t>(msgObj, kMsgObjGroup);
                        snap->ui.messageId = ReadField<int32_t>(msgObj, kMsgObjId);
                    }
                }
            }

            auto subMenu = SafeReadPtr<const uint8_t*>(kSubMenu);
            if (subMenu != nullptr)
            {
                snap->ui.subMenuMode = ReadField<int32_t>(subMenu, kSubMenuMode);
                auto fileUi = ReadField<const uint8_t*>(subMenu, kSubMenuFile);
                if (fileUi != nullptr)
                    snap->ui.fileOpen = (ReadField<uint32_t>(fileUi, kGuiFileFlags) & kGuiFileOpenMask) != 0 ? 1 : 0;
                auto invUi = ReadField<const uint8_t*>(subMenu, kSubMenuUi);
                if (invUi != nullptr)
                {
                    snap->ui.inventoryCursor = ReadField<int32_t>(invUi, kSubMenuCursor);
                    snap->ui.partnerCursor = ReadField<int32_t>(invUi, kSubMenuPartnerCursor);
                    snap->ui.onPersonal = ReadField<uint8_t>(invUi, kSubMenuOnPersonal);
                    snap->ui.partnerOnPersonal = ReadField<uint8_t>(invUi, kSubMenuPartnerPersonal);
                }
            }

            auto fade = SafeReadPtr<const uint8_t*>(kFade);
            if (fade != nullptr)
            {
                auto fadeUi = ReadField<const uint8_t*>(fade, kFadeUi);
                if (fadeUi != nullptr)
                {
                    snap->ui.fadeColor = ReadField<uint32_t>(fadeUi, kFadeColor);
                    snap->ui.fadeDone = ReadField<uint8_t>(fadeUi, kFadeDone);
                }
            }

            auto evtDemo = SafeReadPtr<const uint8_t*>(kEventDemo);
            if (evtDemo != nullptr)
                snap->ui.eventSkippable = (ReadField<uint32_t>(evtDemo, kEventDemoFlags) & kEventDemoSkippable) != 0 ? 1 : 0;

            auto saveMgr = SafeReadPtr<const uint8_t*>(kSaveManager);
            if (saveMgr != nullptr)
            {
                snap->ui.saveSlot = ReadField<int32_t>(saveMgr, kSaveSlotOffset);
                auto cSave = ReadField<const uint8_t*>(saveMgr, kSaveManagerObj);
                if (cSave != nullptr)
                {
                    snap->ui.saveOp = ReadField<int32_t>(cSave, kSaveOp);
                    snap->ui.saveBusy = ReadField<int32_t>(cSave, kSaveBusy) != 0 ? 1 : 0;
                }
            }

            snap->ui.inventoryOpen = snap->gamePhase == kPhaseSubScreen ? 1 : 0;
            snap->ui.mapOpen = (snap->gamePhase == kPhaseMap || snap->ui.subMenuMode == 8) ? 1 : 0;
            snap->ui.pauseOpen = snap->ui.subMenuMode == 9 ? 1 : 0;
            snap->ui.doorActive = (snap->snapshotFlags & kSnapshotRoomLoading) != 0 ? 1 : 0;
            snap->ui.movieActive = snap->gamePhase == kPhaseMovie ? 1 : 0;
            snap->ui.eventActive = (snap->gamePhase == kPhaseEvent || snap->gamePhase == kPhaseEventDemo ||
                                    snap->gamePhase == kPhaseUpCut)
                                       ? 1
                                       : 0;
            snap->ui.deadActive = snap->gamePhase == kPhaseDead ? 1 : 0;

            snap->snapshotFlags |= kSnapshotValid;
            return true;
        });
    }

    // --- Main-thread Debug Actions --------------------------------------------------------------

    uint8_t* ResolveTargetPlayerUnit(int32_t charIndex)
    {
        auto players = SafeReadPtr<uint8_t*>(kPlayerManager);
        if (players == nullptr)
            return nullptr;
        uint8_t* ctrl = *reinterpret_cast<uint8_t**>(players + kPlayerControlled);
        uint8_t* partner = *reinterpret_cast<uint8_t**>(players + kPlayerPartner);
        if (charIndex < 0)
            return ctrl;
        int32_t dummyMax = 0;
        if (IdentifyPlayerCharId(ctrl, dummyMax) == charIndex)
            return ctrl;
        if (IdentifyPlayerCharId(partner, dummyMax) == charIndex)
            return partner;
        return nullptr;
    }

    int ResolveTargetCharIndex(int32_t charIndex)
    {
        if (charIndex == 0 || charIndex == 1)
            return charIndex;
        auto players = SafeReadPtr<uint8_t*>(kPlayerManager);
        if (players == nullptr)
            return -1;
        int32_t dummyMax = 0;
        return IdentifyPlayerCharId(*reinterpret_cast<uint8_t**>(players + kPlayerControlled), dummyMax);
    }

    uint8_t* ResolveBagPtr(int32_t charIndex)
    {
        int idx = ResolveTargetCharIndex(charIndex);
        if (idx < 0 || idx > 1)
            return nullptr;
        auto sItem = SafeReadPtr<uint8_t*>(kItemManager);
        return sItem != nullptr ? sItem + kBagOffsets[idx] : nullptr;
    }

    bool SetBagSlotDirect(uint8_t* bag, int32_t slot, int32_t itemId, int32_t count)
    {
        if (bag == nullptr || slot < 0 || slot >= static_cast<int32_t>(kBagSlotCount))
            return false;
        auto slots = reinterpret_cast<int32_t*>(bag + kBagSlotsOffset);
        if (slot > 0 && slots[slot * 2] == kFillerItem)
            slot -= 1;

        int32_t old = slots[slot * 2];
        bool oldTwoSlot = IsTwoSlotItem(old) && slot + 1 < static_cast<int32_t>(kBagSlotCount) &&
                          slots[(slot + 1) * 2] == kFillerItem;

        if (itemId == 0)
        {
            slots[slot * 2] = 0;
            slots[slot * 2 + 1] = 0;
            if (oldTwoSlot)
            {
                slots[(slot + 1) * 2] = 0;
                slots[(slot + 1) * 2 + 1] = 0;
            }
            if (ReadField<int32_t>(bag, kBagEquippedSlot) == slot)
                reinterpret_cast<BagEquipSlotFn>(kBagEquipSlotFn)(bag, -1);
            return true;
        }

        if (IsTwoSlotItem(itemId))
        {
            bool nextFree = slot + 1 < static_cast<int32_t>(kBagSlotCount) &&
                            (oldTwoSlot || slots[(slot + 1) * 2] == 0 || slots[(slot + 1) * 2] == kFillerItem);
            if ((slot % 2) != 0 || !nextFree)
                return false;
            slots[(slot + 1) * 2] = kFillerItem;
            slots[(slot + 1) * 2 + 1] = 1;
        }
        else if (oldTwoSlot)
        {
            slots[(slot + 1) * 2] = 0;
            slots[(slot + 1) * 2 + 1] = 0;
        }

        slots[slot * 2] = itemId;
        slots[slot * 2 + 1] = count;
        return true;
    }

    bool ExecuteActionGuarded(const DebugAction& a, bool inRoomPlayable, bool* outPendingLoad)
    {
        return biorand::GuardedOr(false, [&]
        {
            switch (static_cast<DebugActionKind>(a.kind))
            {
            case DebugActionKind::WarpRoom:
                if (!inRoomPlayable)
                    return false;
                return biorand::RequestRoomWarp(a.i0, a.i1);

            case DebugActionKind::Teleport:
            {
                if (!inRoomPlayable)
                    return false;
                uint8_t* unit = ResolveTargetPlayerUnit(a.i0);
                if (unit == nullptr)
                    return false;
                WriteField<float>(unit, kUnitPos + 0, a.f0);
                WriteField<float>(unit, kUnitPos + 4, a.f1);
                WriteField<float>(unit, kUnitPos + 8, a.f2);
                if ((a.flags & kDebugTeleportSetYaw) != 0)
                    reinterpret_cast<SetYawFn>(kUnitSetYawFn)(unit, a.f3);
                return true;
            }

            case DebugActionKind::GiveItem:
            {
                if (!inRoomPlayable)
                    return false;
                uint8_t* bag = ResolveBagPtr(a.i2);
                if (bag == nullptr)
                    return false;
                return reinterpret_cast<BagAddItemFn>(kBagAddItemFn)(bag, a.i0, a.i1) >= 0;
            }

            case DebugActionKind::SetBagSlot:
            {
                if (!inRoomPlayable)
                    return false;
                uint8_t* bag = ResolveBagPtr(a.i0);
                return SetBagSlotDirect(bag, a.i1, a.i2, a.i3);
            }

            case DebugActionKind::EquipSlot:
            {
                if (!inRoomPlayable)
                    return false;
                uint8_t* bag = ResolveBagPtr(a.i0);
                if (bag == nullptr)
                    return false;
                reinterpret_cast<BagEquipSlotFn>(kBagEquipSlotFn)(bag, a.i1);
                return true;
            }

            case DebugActionKind::ClearBag:
            {
                if (!inRoomPlayable)
                    return false;
                int start = a.i0 == 2 ? 0 : ResolveTargetCharIndex(a.i0);
                int end = a.i0 == 2 ? 1 : start;
                if (start < 0 || start > 1)
                    return false;
                for (int c = start; c <= end; c++)
                {
                    uint8_t* bag = ResolveBagPtr(c);
                    if (bag == nullptr)
                        return false;
                    reinterpret_cast<BagEquipSlotFn>(kBagEquipSlotFn)(bag, -1);
                    for (int s = 0; s < static_cast<int>(kBagSlotCount); s++)
                    {
                        WriteField<int32_t>(bag, kBagSlotsOffset + s * 8 + 0, 0);
                        WriteField<int32_t>(bag, kBagSlotsOffset + s * 8 + 4, 0);
                    }
                }
                return true;
            }

            case DebugActionKind::SetFlag:
            {
                auto sFlag = SafeReadPtr<void*>(kFlagManager);
                if (sFlag == nullptr)
                    return false;
                reinterpret_cast<FlagSetFn>(kFlagSetFn)(sFlag, static_cast<uint32_t>(a.i0),
                                                        static_cast<uint32_t>(a.i1));
                return true;
            }

            case DebugActionKind::SaveSlot:
            {
                if (!inRoomPlayable)
                    return false;
                auto saveMgr = SafeReadPtr<uint8_t*>(kSaveManager);
                if (saveMgr == nullptr)
                    return false;
                auto cSave = ReadField<const uint8_t*>(saveMgr, kSaveManagerObj);
                if (cSave == nullptr || ReadField<int32_t>(cSave, kSaveOp) != 0 ||
                    ReadField<int32_t>(cSave, kSaveBusy) != 0)
                    return false;
                saveMgr[kSavePointOffset] = static_cast<uint8_t>(biorand::SavePointForRoom(biorand::CurrentRoom()));
                return reinterpret_cast<SaveReqFn>(kSaveRequestFn)(saveMgr, a.i0, 0) != 0;
            }

            case DebugActionKind::LoadSlot:
            {
                auto saveMgr = SafeReadPtr<uint8_t*>(kSaveManager);
                if (saveMgr == nullptr)
                    return false;
                auto cSave = ReadField<const uint8_t*>(saveMgr, kSaveManagerObj);
                if (cSave == nullptr || ReadField<int32_t>(cSave, kSaveOp) != 0 ||
                    ReadField<int32_t>(cSave, kSaveBusy) != 0)
                    return false;
                bool ok = reinterpret_cast<SaveReqFn>(kLoadRequestFn)(saveMgr, a.i0, 0) != 0;
                if (ok && outPendingLoad != nullptr)
                    *outPendingLoad = true;
                return ok;
            }

            case DebugActionKind::SwitchCharacter:
            {
                if (!inRoomPlayable)
                    return false;
                auto players = SafeReadPtr<uint8_t*>(kPlayerManager);
                if (players == nullptr)
                    return false;
                void* ctrl = *reinterpret_cast<void**>(players + kPlayerControlled);
                void* partner = *reinterpret_cast<void**>(players + kPlayerPartner);
                if (ctrl == nullptr || partner == nullptr)
                    return false;
                if (a.i0 >= 0)
                {
                    int32_t dummyMax = 0;
                    if (IdentifyPlayerCharId(ctrl, dummyMax) == a.i0)
                        return true;
                }
                reinterpret_cast<SwapPlayerFn>(kPlayerSwapFn)(players, 0);
                return true;
            }

            case DebugActionKind::SetHp:
            {
                if (!inRoomPlayable)
                    return false;
                uint8_t* unit = ResolveTargetPlayerUnit(a.i0);
                if (unit == nullptr)
                    return false;
                WriteField<int32_t>(unit, kUnitHealth, a.i1);
                return true;
            }

            case DebugActionKind::SetInvincible:
                biorand::SetInvincible(a.i0 != 0);
                return true;

            case DebugActionKind::SetTeamMode:
            {
                if (!inRoomPlayable)
                    return false;
                auto players = SafeReadPtr<uint8_t*>(kPlayerManager);
                if (players == nullptr)
                    return false;
                reinterpret_cast<SetTeamModeFn>(kPlayerSetTeamFn)(players, static_cast<uint8_t>(a.i0 != 0 ? 1 : 0));
                return true;
            }

            case DebugActionKind::SetSpeedMultiplier:
                return true; // Applied under lock by caller when BotSpeedEnabled() is true.

            case DebugActionKind::OpenItemBox:
            {
                if (!inRoomPlayable)
                    return false;
                const char* reason = "";
                bool ok = biorand::ItemBoxDebugOpen(&reason);
                if (!ok)
                    biorand::Log("bot: item box not opened: %s", reason);
                return ok;
            }

            default:
                return false;
            }
        });
    }

    bool TryCompletePendingLoadGuarded(bool* outStillPending)
    {
        *outStillPending = true;
        auto result = biorand::GuardedResult([&]
        {
            auto saveMgr = SafeReadPtr<uint8_t*>(kSaveManager);
            if (saveMgr == nullptr)
                return false;
            auto cSave = ReadField<const uint8_t*>(saveMgr, kSaveManagerObj);
            if (cSave == nullptr)
                return false;
            if (ReadField<int32_t>(cSave, kSaveOp) != 0 || ReadField<int32_t>(cSave, kSaveBusy) != 0)
                return true;

            *outStillPending = false;
            if (ReadField<int32_t>(cSave, kSaveResult) != 0)
                return false;

            auto gameState = SafeReadPtr<void*>(kGameState);
            auto sArea = SafeReadPtr<void*>(kArea);
            if (gameState == nullptr || sArea == nullptr)
                return false;
            reinterpret_cast<GameStateSetModeFn>(kGameStateSetModeFn)(gameState, 2);
            auto vtable = *reinterpret_cast<void* const* const*>(sArea);
            reinterpret_cast<ChangeAreaFn>(vtable[kAreaChangeAreaSlot])(sArea, reinterpret_cast<const void*>(kAreaGameStartDti));
            return true;
        });
        if (!result)
        {
            *outStillPending = false;
            return false;
        }
        return *result;
    }

    // NewGame: what the title does from the difficulty menu confirm (0x5EC9E8..0x5ECA53) through the Game Setup
    // confirm (state 0x31, 0x5ED1DC..0x5ED241), without the menus: sGameState+0x34 = difficulty,
    // 0x59D530(sGameState, 0), sGameState::setMode(0), sArea::changeArea(aInGameStart). Game Setup itself only
    // edits profile options (control type, subtitles...), which the confirm does not pass on.
    NewGameResult ExecuteNewGameGuarded(const DebugAction& a, const char** reason)
    {
        *reason = "fault in game memory";
        auto result = biorand::GuardedResult([&]() -> NewGameResult
        {
            auto sArea = SafeReadPtr<void*>(kArea);
            const uint8_t* gui = FindTitleGui(sArea);
            if (gui == nullptr || IdentifyGameArea(sArea) != GameArea::Title)
            {
                *reason = "no title screen";
                return NewGameResult::Failed;
            }
            int32_t state = ReadField<int32_t>(gui, kTitleGuiState);
            if (!TitleStateAllowsNewGame(state))
            {
                *reason = "title is not at the main menu or difficulty menu";
                return NewGameResult::Failed;
            }
            auto gameState = SafeReadPtr<uint8_t*>(kGameState);
            if (gameState == nullptr)
            {
                *reason = "no sGameState";
                return NewGameResult::Failed;
            }
            if ((static_cast<uint32_t>(a.i1) & kNewGameDryRun) != 0)
            {
                *reason = "dry run, nothing changed";
                return NewGameResult::DryRunOk;
            }
            WriteField<int32_t>(gameState, kGameStateDifficulty, a.i0);
            reinterpret_cast<GameStateSetFlag60Fn>(kGameStateSetFlag60Fn)(gameState, 0);
            reinterpret_cast<GameStateSetModeFn>(kGameStateSetModeFn)(gameState, kGameStateModeNewGame);
            auto vtable = *reinterpret_cast<void* const* const*>(sArea);
            reinterpret_cast<ChangeAreaFn>(vtable[kAreaChangeAreaSlot])(sArea, reinterpret_cast<const void*>(kAreaGameStartDti));
            // Park the title GUI at its "starting" state so a held Enter/Esc or a key press cannot move it
            // on before the area change lands. The Extras start (code around 0x5ED9CE, where it calls
            // setFlag60(1)) sets state 0x3A the same way.
            WriteField<int32_t>(const_cast<uint8_t*>(gui), kTitleGuiState, kTitleStateMaxKnown);
            *reason = "aInGameStart requested";
            return NewGameResult::Started;
        });
        return result ? *result : NewGameResult::Failed;
    }

    // Fresh (this frame) version of the snapshot's CanSkipMovie inputs.
    bool CanSkipMovieNowGuarded()
    {
        return biorand::GuardedOr(false, [&]
        {
            auto sArea = SafeReadPtr<const void*>(kArea);
            GameArea area = IdentifyGameArea(sArea);
            int32_t phase = -1;
            auto roomControl = SafeReadPtr<const uint8_t*>(kRoomControl);
            if (roomControl != nullptr)
                phase = ReadField<int32_t>(roomControl, kRoomControlPhase);
            bool eventActive = phase == kPhaseEvent || phase == kPhaseEventDemo || phase == kPhaseUpCut;
            bool skippable = false;
            auto evtDemo = SafeReadPtr<const uint8_t*>(kEventDemo);
            if (evtDemo != nullptr)
                skippable = (ReadField<uint32_t>(evtDemo, kEventDemoFlags) & kEventDemoSkippable) != 0;
            TitleScreen screen = TitleScreen::None;
            if (const uint8_t* gui = FindTitleGui(sArea))
                screen = ClassifyTitleState(ReadField<int32_t>(gui, kTitleGuiState));
            return CanSkipMovie(area, phase, eventActive, skippable, screen);
        });
    }

    // SkipMovie: the movie player (update 0x5FAB90) skips only on a fresh skip input (keyboard trigger mask
    // [*0xE2E148+0x160] & 0x8050000, a pad button or a mouse button) and then asks canSkip (0x5FB2D0); there is
    // no skip call to make. So tap Esc through the bot input for kSkipTapFrames polled frames. The tap is set
    // in the late hook before its TTL decrement, hence +1. Refused while the client holds input.
    constexpr uint32_t kSkipTapFrames = 4;
    constexpr uint8_t kDikEscape = 0x01;

    bool TapSkipLocked(const char** reason)
    {
        if (s_inputTtlRemaining > 0)
        {
            *reason = "client input active";
            return false;
        }
        std::memset(&s_input, 0, sizeof(s_input));
        s_input.flags = kInputKeyboard;
        s_input.keys[kDikEscape] = 0x80;
        s_inputTtlRemaining = kSkipTapFrames + 1;
        s_skipTapActive = true;
        *reason = "Esc tapped";
        return true;
    }

    bool AreaChangeInFlightLocked()
    {
        return s_areaChangeInFlight && GetTickCount64() - s_areaChangeMs < kAreaChangeTimeoutMs;
    }

    void MarkAreaChangeLocked()
    {
        s_areaChangeInFlight = true;
        s_areaChangeMs = GetTickCount64();
    }

    void ApplyGlobalSpeedGuarded(float speed)
    {
        biorand::Guarded([&]
        {
            auto sMain = SafeReadPtr<uint8_t*>(kMain);
            if (sMain != nullptr)
                WriteField<float>(sMain, kMainGlobalSpeed, speed);
        });
    }

    void NudgePadHotplugGuarded()
    {
        biorand::Guarded([&]
        {
            auto sPad = SafeReadPtr<uint8_t*>(kPadManager);
            if (sPad != nullptr && ReadField<uint8_t>(sPad, kPadSlot0DeviceType) == 0)
            {
                // sPad::attachSlot (0x753EF0) throttles probes for 1000 ms using mTimer - lastHotplugMs.
                // Match sPad::init (0x7500A5) with -1024 so the next poll probes virtual controller 0 at once.
                WriteField<int32_t>(sPad, kPadSlot0LastHotplugMs, -1024);
            }
        });
    }

    // Intentionally callable off the game thread (on pipe client connect/disconnect) because the
    // unfocused main loop (0x755D94) skips frames while sApp+0x20 == 0, preventing BotOnLateFrame
    // from running until sApp+0x20 is set. Keep this the only off-thread write to game memory.
    void UpdateAppBackgroundKeepAlive(bool enable)
    {
        EnterCriticalSection(&s_lock);
        bool needWrite = false;
        uint8_t targetValue = 0;
        if (enable)
        {
            needWrite = true;
            targetValue = 1;
        }
        else if (s_savedAppBgValid)
        {
            needWrite = true;
            targetValue = s_savedAppBg;
        }
        bool captureSaved = enable && !s_savedAppBgValid;
        LeaveCriticalSection(&s_lock);

        if (!needWrite)
            return;

        uint8_t prev = 0;
        bool wrote = biorand::GuardedOr(false, [&]
        {
            auto app = SafeReadPtr<uint8_t*>(kApp);
            if (app == nullptr)
                return false;
            if (captureSaved)
                prev = ReadField<uint8_t>(app, kAppRunInBg);
            WriteField<uint8_t>(app, kAppRunInBg, targetValue);
            return true;
        });

        if (wrote)
        {
            EnterCriticalSection(&s_lock);
            if (enable && captureSaved)
            {
                s_savedAppBg = prev;
                s_savedAppBgValid = true;
            }
            else if (!enable)
            {
                s_savedAppBgValid = false;
            }
            LeaveCriticalSection(&s_lock);
        }
    }

    // --- Hooked game loop entry points ----------------------------------------------------------

    void __fastcall Hook_BotLateFrame(void* self, void* /*edx*/)
    {
        if (s_realGameToolMove != nullptr)
            s_realGameToolMove(self);
        biorand::BotOnLateFrame();
    }

    void __fastcall Hook_BotGameKeyboardMove(void* self, void* /*edx*/)
    {
        uint8_t* app = nullptr;
        uint8_t prevFocused = 0;
        bool forcedFocus = false;
        if (biorand::BotEnabled() && biorand::BotWantsInput())
        {
            forcedFocus = biorand::GuardedOr(false, [&]
            {
                app = SafeReadPtr<uint8_t*>(kApp);
                if (app == nullptr)
                    return false;
                prevFocused = ReadField<uint8_t>(app, kAppFocused);
                if (prevFocused != 0)
                    return false;
                WriteField<uint8_t>(app, kAppFocused, 1);
                return true;
            });
        }

        if (s_realGameKeyboardMove != nullptr)
            s_realGameKeyboardMove(self);

        if (forcedFocus)
        {
            biorand::Guarded([&]
            {
                WriteField<uint8_t>(app, kAppFocused, prevFocused);
            });
        }
    }

    // --- Input clear / action draining ----------------------------------------------------------

    void ClearInputLocked()
    {
        std::memset(&s_input, 0, sizeof(s_input));
        s_inputTtlRemaining = 0;
        s_skipTapActive = false;
    }

    bool ActionCanRunOutsideRoom(const DebugAction& a)
    {
        auto kind = static_cast<DebugActionKind>(a.kind);
        return kind == DebugActionKind::LoadSlot || kind == DebugActionKind::SetFlag ||
               kind == DebugActionKind::SetInvincible || kind == DebugActionKind::SetSpeedMultiplier ||
               kind == DebugActionKind::NewGame || kind == DebugActionKind::SkipMovie;
    }

    const char* NewGameResultName(NewGameResult r)
    {
        switch (r)
        {
        case NewGameResult::Started:
            return "started";
        case NewGameResult::DryRunOk:
            return "dry run ok";
        case NewGameResult::Failed:
            return "failed";
        default:
            return "?";
        }
    }

    // Pipe thread, s_lock held: early, specific rejections from the last published snapshot (at most a frame
    // old). The game thread checks NewGame and SkipMovie again before acting.
    bool AdmitTitleActionLocked(const DebugAction& a, char* msg, size_t msgSize)
    {
        auto kind = static_cast<DebugActionKind>(a.kind);
        const Snapshot& snap = s_latestSnapshot;
        if (kind == DebugActionKind::LoadSlot || kind == DebugActionKind::NewGame)
        {
            TitleAdmission verdict = kind == DebugActionKind::LoadSlot
                ? AdmitLoadSlot(s_newGameQueued, AreaChangeInFlightLocked())
                : AdmitNewGame(snap.gameArea, snap.title.state, s_newGameQueued, AreaChangeInFlightLocked(),
                               s_pendingLoadTransition);
            switch (verdict)
            {
            case TitleAdmission::Ok:
                break;
            case TitleAdmission::NewGameQueued:
                std::snprintf(msg, msgSize, kind == DebugActionKind::NewGame ? "a NewGame is already queued"
                                                                             : "a NewGame is queued");
                return false;
            case TitleAdmission::AreaChange:
                std::snprintf(msg, msgSize, "an area change is in progress");
                return false;
            case TitleAdmission::LoadPending:
                std::snprintf(msg, msgSize, "a LoadSlot is in progress");
                return false;
            case TitleAdmission::NotAtMainMenu:
                std::snprintf(msg, msgSize, "not at the title main menu (area %d, state %d)",
                              static_cast<int>(snap.gameArea), static_cast<int>(snap.title.state));
                return false;
            }
        }
        if (kind == DebugActionKind::SkipMovie)
        {
            if (!CanSkipMovie(static_cast<GameArea>(snap.gameArea), snap.gamePhase, snap.ui.eventActive != 0,
                              snap.ui.eventSkippable != 0, static_cast<TitleScreen>(snap.title.screen)))
            {
                std::snprintf(msg, msgSize, "nothing to skip (area %d, phase %d)", static_cast<int>(snap.gameArea),
                              static_cast<int>(snap.gamePhase));
                return false;
            }
            if (s_inputTtlRemaining > 0)
            {
                std::snprintf(msg, msgSize, "client input active");
                return false;
            }
        }
        return true;
    }

    // Runs NewGame / SkipMovie on the game thread. Returns true when a phase transition was requested.
    bool RunTitleAction(const QueuedAction& item)
    {
        auto kind = static_cast<DebugActionKind>(item.action.kind);
        if (kind == DebugActionKind::SkipMovie)
        {
            const char* reason = "nothing to skip";
            if (CanSkipMovieNowGuarded())
            {
                EnterCriticalSection(&s_lock);
                TapSkipLocked(&reason);
                LeaveCriticalSection(&s_lock);
            }
            biorand::Log("bot: action #%u SkipMovie: %s", item.actionId, reason);
            return false;
        }

        EnterCriticalSection(&s_lock);
        bool loadPending = s_pendingLoadTransition;
        bool areaChange = AreaChangeInFlightLocked();
        LeaveCriticalSection(&s_lock);

        const char* reason = loadPending ? "a LoadSlot is in progress" : "an area change is in progress";
        NewGameResult result = loadPending || areaChange ? NewGameResult::Failed
                                                         : ExecuteNewGameGuarded(item.action, &reason);

        EnterCriticalSection(&s_lock);
        s_newGameQueued = false;
        s_newGameResult = result;
        if (result == NewGameResult::Started)
            MarkAreaChangeLocked();
        LeaveCriticalSection(&s_lock);

        biorand::Log("bot: action #%u NewGame difficulty=%d flags=%d: %s (%s)", item.actionId, item.action.i0,
                     item.action.i1, NewGameResultName(result), reason);
        return result == NewGameResult::Started;
    }

    void DrainQueuedActions(bool inRoomPlayable)
    {
        for (;;)
        {
            QueuedAction item{};
            EnterCriticalSection(&s_lock);
            int found = -1;
            for (size_t i = 0; i < s_actionQueue.size(); i++)
            {
                if (inRoomPlayable || ActionCanRunOutsideRoom(s_actionQueue[i].action))
                {
                    found = static_cast<int>(i);
                    break;
                }
            }
            if (found < 0)
            {
                LeaveCriticalSection(&s_lock);
                return;
            }
            item = s_actionQueue[static_cast<size_t>(found)];
            s_actionQueue.erase(s_actionQueue.begin() + found);
            if (static_cast<DebugActionKind>(item.action.kind) == DebugActionKind::SetSpeedMultiplier &&
                biorand::BotSpeedEnabled())
            {
                s_speedMultiplier = item.action.f0;
            }
            LeaveCriticalSection(&s_lock);

            auto queuedKind = static_cast<DebugActionKind>(item.action.kind);
            if (queuedKind == DebugActionKind::NewGame || queuedKind == DebugActionKind::SkipMovie)
            {
                if (RunTitleAction(item))
                    return; // aInGameStart requested; stop draining until the next frame.
                continue;
            }

            bool pendingLoad = false;
            bool ok = ExecuteActionGuarded(item.action, inRoomPlayable, &pendingLoad);
            if (pendingLoad)
            {
                EnterCriticalSection(&s_lock);
                s_pendingLoadTransition = true;
                s_loadRequestedMs = GetTickCount64();
                LeaveCriticalSection(&s_lock);
            }
            biorand::Log("bot: action #%u kind=%u %s", item.actionId, item.action.kind, ok ? "ok" : "rejected");

            auto kind = static_cast<DebugActionKind>(item.action.kind);
            if (ok && (kind == DebugActionKind::WarpRoom || kind == DebugActionKind::SaveSlot ||
                       kind == DebugActionKind::LoadSlot))
            {
                return; // Phase transition requested; stop draining until next playable frame.
            }
        }
    }

    void PublishSnapshot(uint32_t sourceFlag, int32_t roomPhaseState, bool advanceFrame)
    {
        EnterCriticalSection(&s_lock);
        uint32_t nextFrame = advanceFrame ? s_frameNumber + 1 : s_frameNumber;
        int32_t transitionRoom = s_lastTransitionRoom;
        int32_t transitionEntry = s_lastTransitionEntry;
        uint32_t inputTtl = s_inputTtlRemaining;
        bool inputActive = inputTtl > 0 && (s_input.flags & (kInputKeyboard | kInputPad | kInputSuppressHuman)) != 0;
        float speed = s_speedMultiplier;
        NewGameResult newGameResult = s_newGameResult;
        LeaveCriticalSection(&s_lock);

        bool invincible = biorand::IsInvincible();
        bool speedEnabled = biorand::BotSpeedEnabled();

        Snapshot local{};
        if (!CaptureSnapshotGuarded(&local, nextFrame, sourceFlag, roomPhaseState, invincible, transitionRoom,
                                transitionEntry, speedEnabled, speed, inputTtl, inputActive))
        {
            return;
        }
        CaptureTitleGuarded(&local, newGameResult);

        EnterCriticalSection(&s_lock);
        if (advanceFrame)
            s_frameNumber = nextFrame;
        local.frameNumber = s_frameNumber;
        s_latestSnapshot = local;
        if (local.gameArea != static_cast<int32_t>(GameArea::Title))
            s_areaChangeInFlight = false;
        if (sourceFlag == kSnapshotFromRoomHook)
            s_publishedInRoomThisFrame = true;
        if (advanceFrame)
            WakeAllConditionVariable(&s_frameCv);
        LeaveCriticalSection(&s_lock);
    }

    // --- Overlapped Pipe I/O --------------------------------------------------------------------

    bool WaitIo(HANDLE pipe, OVERLAPPED* ov, DWORD* transferred)
    {
        HANDLE waitHandles[2] = {ov->hEvent, s_stopEvent};
        DWORD w = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0)
            return GetOverlappedResult(pipe, ov, transferred, FALSE) != FALSE;
        CancelIoEx(pipe, ov);
        DWORD dummy = 0;
        GetOverlappedResult(pipe, ov, &dummy, TRUE);
        return false;
    }

    bool ConnectClient(HANDLE pipe)
    {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (ov.hEvent == nullptr)
            return false;

        bool ok = false;
        if (ConnectNamedPipe(pipe, &ov))
        {
            ok = true;
        }
        else
        {
            DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED)
                ok = true;
            else if (err == ERROR_IO_PENDING)
            {
                DWORD dummy = 0;
                ok = WaitIo(pipe, &ov, &dummy);
            }
        }
        CloseHandle(ov.hEvent);
        return ok;
    }

    bool ReadExact(HANDLE pipe, void* buf, size_t size)
    {
        auto out = static_cast<uint8_t*>(buf);
        size_t offset = 0;
        while (offset < size)
        {
            if (s_stopRequested != 0)
                return false;
            OVERLAPPED ov{};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (ov.hEvent == nullptr)
                return false;

            DWORD n = 0;
            BOOL immediate = ReadFile(pipe, out + offset, static_cast<DWORD>(size - offset), &n, &ov);
            bool ok = false;
            if (immediate)
                ok = n > 0;
            else if (GetLastError() == ERROR_IO_PENDING)
                ok = WaitIo(pipe, &ov, &n) && n > 0;

            CloseHandle(ov.hEvent);
            if (!ok)
                return false;
            offset += n;
        }
        return true;
    }

    bool WriteExact(HANDLE pipe, const void* buf, size_t size)
    {
        auto in = static_cast<const uint8_t*>(buf);
        size_t offset = 0;
        while (offset < size)
        {
            if (s_stopRequested != 0)
                return false;
            OVERLAPPED ov{};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (ov.hEvent == nullptr)
                return false;

            DWORD n = 0;
            BOOL immediate = WriteFile(pipe, in + offset, static_cast<DWORD>(size - offset), &n, &ov);
            bool ok = false;
            if (immediate)
                ok = n > 0;
            else if (GetLastError() == ERROR_IO_PENDING)
                ok = WaitIo(pipe, &ov, &n) && n > 0;

            CloseHandle(ov.hEvent);
            if (!ok)
                return false;
            offset += n;
        }
        return true;
    }

    bool SendAck(HANDLE pipe, uint32_t seq, Status status, uint32_t frameNumber, uint32_t actionId, const char* msg)
    {
        MessageHeader hdr{};
        hdr.magic = kMagic;
        hdr.version = kProtocolVersion;
        hdr.type = static_cast<uint16_t>(status >= Status::Ok ? MessageType::AckReply : MessageType::ErrorReply);
        hdr.seq = seq;
        hdr.payloadSize = sizeof(Ack);

        Ack ack{};
        ack.status = static_cast<int32_t>(status);
        ack.frameNumber = frameNumber;
        ack.actionId = actionId;
        if (msg != nullptr)
            _snprintf_s(ack.message, sizeof(ack.message), _TRUNCATE, "%s", msg);

        uint8_t wire[sizeof(MessageHeader) + sizeof(Ack)];
        std::memcpy(wire, &hdr, sizeof(hdr));
        std::memcpy(wire + sizeof(hdr), &ack, sizeof(ack));
        return WriteExact(pipe, wire, sizeof(wire));
    }

    bool SendSnapshot(HANDLE pipe, uint32_t seq, const Snapshot& snap)
    {
        MessageHeader hdr{};
        hdr.magic = kMagic;
        hdr.version = kProtocolVersion;
        hdr.type = static_cast<uint16_t>(MessageType::SnapshotReply);
        hdr.seq = seq;
        hdr.payloadSize = sizeof(Snapshot);

        if (!WriteExact(pipe, &hdr, sizeof(hdr)))
            return false;
        return WriteExact(pipe, &snap, sizeof(snap));
    }

    bool HandleClientMessage(HANDLE pipe, const MessageHeader& hdr)
    {
        if (!ValidateRequestHeader(hdr))
        {
            if (hdr.payloadSize > 0 && hdr.payloadSize <= 4096)
            {
                std::vector<uint8_t> discard(hdr.payloadSize);
                if (!ReadExact(pipe, discard.data(), discard.size()))
                    return false;
            }
            else if (hdr.payloadSize > 4096)
            {
                SendAck(pipe, hdr.seq, Status::InvalidRequest, 0, 0, "payload too large");
                return false;
            }
            return SendAck(pipe, hdr.seq, Status::InvalidRequest, 0, 0, "invalid header");
        }

        auto type = static_cast<MessageType>(hdr.type);
        std::vector<uint8_t> payload(hdr.payloadSize);
        if (hdr.payloadSize > 0 && !ReadExact(pipe, payload.data(), payload.size()))
            return false;

        switch (type)
        {
        case MessageType::Ping:
        {
            EnterCriticalSection(&s_lock);
            uint32_t frame = s_frameNumber;
            LeaveCriticalSection(&s_lock);
            return SendAck(pipe, hdr.seq, Status::Ok, frame, 0, "pong");
        }

        case MessageType::GetSnapshot:
        {
            EnterCriticalSection(&s_lock);
            Snapshot snap = s_latestSnapshot;
            LeaveCriticalSection(&s_lock);
            return SendSnapshot(pipe, hdr.seq, snap);
        }

        case MessageType::WaitNextFrame:
        {
            SnapshotRequest req{};
            std::memcpy(&req, payload.data(), sizeof(req));
            uint32_t timeoutMs = req.timeoutMs == 0 ? kDefaultWaitTimeoutMs : req.timeoutMs;
            if (timeoutMs > kMaxWaitTimeoutMs)
                timeoutMs = kMaxWaitTimeoutMs;

            ULONGLONG deadline = GetTickCount64() + timeoutMs;
            Snapshot snap{};
            bool gotFrame = false;

            EnterCriticalSection(&s_lock);
            while (s_stopRequested == 0 && s_latestSnapshot.frameNumber <= req.afterFrame)
            {
                ULONGLONG now = GetTickCount64();
                if (now >= deadline)
                    break;
                DWORD waitMs = static_cast<DWORD>(deadline - now);
                SleepConditionVariableCS(&s_frameCv, &s_lock, waitMs);
            }
            gotFrame = s_latestSnapshot.frameNumber > req.afterFrame;
            snap = s_latestSnapshot;
            LeaveCriticalSection(&s_lock);

            if (s_stopRequested != 0)
                return false;
            if (gotFrame)
                return SendSnapshot(pipe, hdr.seq, snap);
            return SendAck(pipe, hdr.seq, Status::Timeout, snap.frameNumber, 0, "wait timed out");
        }

        case MessageType::SetInput:
        {
            InputCommand cmd{};
            std::memcpy(&cmd, payload.data(), sizeof(cmd));
            uint32_t ttl = 0;
            if (!ValidateInputCommand(cmd, ttl))
            {
                EnterCriticalSection(&s_lock);
                uint32_t frame = s_frameNumber;
                LeaveCriticalSection(&s_lock);
                return SendAck(pipe, hdr.seq, Status::InvalidRequest, frame, 0, "invalid input ttl");
            }

            EnterCriticalSection(&s_lock);
            if ((cmd.flags & kInputClear) != 0)
            {
                ClearInputLocked();
            }
            else
            {
                s_input = cmd;
                s_inputTtlRemaining = ttl;
                s_skipTapActive = false;
                if ((cmd.flags & kInputPad) != 0)
                    s_virtualPadActive = true;
            }
            uint32_t frame = s_frameNumber;
            LeaveCriticalSection(&s_lock);
            return SendAck(pipe, hdr.seq, Status::Ok, frame, 0, (cmd.flags & kInputClear) != 0 ? "cleared" : "ok");
        }

        case MessageType::ClearInput:
        {
            EnterCriticalSection(&s_lock);
            ClearInputLocked();
            uint32_t frame = s_frameNumber;
            LeaveCriticalSection(&s_lock);
            return SendAck(pipe, hdr.seq, Status::Ok, frame, 0, "cleared");
        }

        case MessageType::DebugAction:
        {
            DebugAction act{};
            std::memcpy(&act, payload.data(), sizeof(act));
            if (!ValidateDebugAction(act, biorand::BotSpeedEnabled()))
            {
                EnterCriticalSection(&s_lock);
                uint32_t frame = s_frameNumber;
                LeaveCriticalSection(&s_lock);
                return SendAck(pipe, hdr.seq, Status::InvalidRequest, frame, 0, "invalid debug action");
            }

            EnterCriticalSection(&s_lock);
            uint32_t frame = s_frameNumber;
            if (s_actionQueue.size() >= 16)
            {
                LeaveCriticalSection(&s_lock);
                return SendAck(pipe, hdr.seq, Status::QueueFull, frame, 0, "action queue full");
            }
            char rejectMsg[64] = {};
            if (!AdmitTitleActionLocked(act, rejectMsg, sizeof(rejectMsg)))
            {
                LeaveCriticalSection(&s_lock);
                return SendAck(pipe, hdr.seq, Status::Rejected, frame, 0, rejectMsg);
            }
            uint32_t actionId = s_nextActionId++;
            s_actionQueue.push_back(QueuedAction{actionId, act});
            if (static_cast<DebugActionKind>(act.kind) == DebugActionKind::NewGame)
            {
                s_newGameQueued = true;
                s_newGameResult = NewGameResult::Queued;
            }
            LeaveCriticalSection(&s_lock);
            return SendAck(pipe, hdr.seq, Status::Ok, frame, actionId, "queued");
        }

        default:
            return SendAck(pipe, hdr.seq, Status::InvalidRequest, 0, 0, "unknown message");
        }
    }

    bool CreateCurrentUserSecurityDescriptor(PSECURITY_DESCRIPTOR* outSd)
    {
        *outSd = nullptr;
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        {
            biorand::Log("bot: OpenProcessToken failed (%u)", static_cast<unsigned>(GetLastError()));
            return false;
        }

        DWORD len = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &len);
        if (len == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            biorand::Log("bot: GetTokenInformation size failed (%u)", static_cast<unsigned>(GetLastError()));
            CloseHandle(token);
            return false;
        }

        std::vector<uint8_t> buf(len);
        if (!GetTokenInformation(token, TokenUser, buf.data(), len, &len))
        {
            biorand::Log("bot: GetTokenInformation failed (%u)", static_cast<unsigned>(GetLastError()));
            CloseHandle(token);
            return false;
        }
        CloseHandle(token);

        auto* user = reinterpret_cast<const TOKEN_USER*>(buf.data());
        LPWSTR sidStr = nullptr;
        if (!ConvertSidToStringSidW(user->User.Sid, &sidStr))
        {
            biorand::Log("bot: ConvertSidToStringSidW failed (%u)", static_cast<unsigned>(GetLastError()));
            return false;
        }

        wchar_t sddl[256] = {};
        bool formatted = biorand::FormatPath(sddl, L"D:P(A;;GA;;;%s)", sidStr);
        LocalFree(sidStr);
        if (!formatted)
        {
            biorand::Log("bot: SDDL string truncated");
            return false;
        }

        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, outSd, nullptr))
        {
            biorand::Log("bot: ConvertStringSecurityDescriptorToSecurityDescriptorW failed (%u)",
                         static_cast<unsigned>(GetLastError()));
            *outSd = nullptr;
            return false;
        }
        return true;
    }

    DWORD WINAPI PipeServerMain(LPVOID)
    {
        wchar_t widePipe[64] = {};
        for (size_t i = 0; i < sizeof(kPipeName) && i < _countof(widePipe); i++)
            widePipe[i] = static_cast<wchar_t>(kPipeName[i]);

        PSECURITY_DESCRIPTOR sd = nullptr;
        if (!CreateCurrentUserSecurityDescriptor(&sd))
        {
            biorand::Log("bot: failed to create current-user pipe security descriptor; pipe disabled");
            return 0;
        }

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = sd;
        sa.bInheritHandle = FALSE;

        // Claim the pipe name exclusively as the first instance and reject remote clients.
        HANDLE pipe = CreateNamedPipeW(
            widePipe,
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            1, 64 * 1024, 64 * 1024, 0, &sa);
        if (pipe == INVALID_HANDLE_VALUE)
        {
            biorand::Log("bot: CreateNamedPipeW failed (%u); refusing to serve",
                         static_cast<unsigned>(GetLastError()));
            LocalFree(sd);
            return 0;
        }

        while (s_stopRequested == 0)
        {
            if (ConnectClient(pipe))
            {
                EnterCriticalSection(&s_lock);
                s_clientConnected = true;
                LeaveCriticalSection(&s_lock);
                UpdateAppBackgroundKeepAlive(true);
                biorand::Log("bot: client connected");

                while (s_stopRequested == 0)
                {
                    MessageHeader hdr{};
                    if (!ReadExact(pipe, &hdr, sizeof(hdr)))
                        break;
                    if (!HandleClientMessage(pipe, hdr))
                        break;
                }

                EnterCriticalSection(&s_lock);
                s_clientConnected = false;
                s_virtualPadActive = false;
                ClearInputLocked();
                LeaveCriticalSection(&s_lock);
                UpdateAppBackgroundKeepAlive(false);
                FlushFileBuffers(pipe);
                DisconnectNamedPipe(pipe);
                biorand::Log("bot: client disconnected (input cleared)");
            }
            else if (s_stopRequested == 0 && WaitForSingleObject(s_stopEvent, 50) != WAIT_TIMEOUT)
            {
                break;
            }
        }
        CloseHandle(pipe);
        LocalFree(sd);
        return 0;
    }
}

namespace biorand
{
    void InstallBotChannel()
    {
        if (!BotEnabled() || s_installed)
            return;

        InitializeCriticalSection(&s_lock);
        InitializeConditionVariable(&s_frameCv);
        s_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (s_stopEvent == nullptr)
        {
            Log("bot: CreateEventW failed; bot channel not installed");
            return;
        }

        s_speedMultiplier = BotSpeedEnabled() ? BotInitialSpeed() : 1.0f;

        EnsureInputHooksInstalled();
        EnsureBotXInputHooksInstalled();
        EnsureInvincibilityHooksInstalled();

        auto lateSlot = reinterpret_cast<void**>(kGameToolMoveSlot);
        s_realGameToolMove = reinterpret_cast<VoidThisFn>(*lateSlot);
        void* lateHook = reinterpret_cast<void*>(&Hook_BotLateFrame);
        bool lateOk = WriteMemory(lateSlot, &lateHook, sizeof(lateHook));
        Log("bot: hook sGameTool::move: %s", lateOk ? "ok" : "failed");

        auto kbSlot = reinterpret_cast<void**>(kGameKeyboardMoveSlot);
        if (reinterpret_cast<uintptr_t>(*kbSlot) == kGameKeyboardMove)
        {
            s_realGameKeyboardMove = reinterpret_cast<VoidThisFn>(*kbSlot);
            void* kbHook = reinterpret_cast<void*>(&Hook_BotGameKeyboardMove);
            bool kbOk = WriteMemory(kbSlot, &kbHook, sizeof(kbHook));
            Log("bot: hook sGameKeyboard::move: %s", kbOk ? "ok" : "failed");
        }
        else
        {
            Log("bot: unexpected sGameKeyboard vtable; unfocused keyboard poll hook skipped");
        }

        s_installed = true;
        s_pipeThread = CreateThread(nullptr, 0, PipeServerMain, nullptr, 0, nullptr);
        Log("bot: named pipe %s ready (speed_multiplier=%s)", kPipeName,
            BotSpeedEnabled() ? "enabled" : "off");
    }

    void ShutdownBotChannel()
    {
        if (!s_installed)
            return;
        InterlockedExchange(&s_stopRequested, 1);
        EnterCriticalSection(&s_lock);
        ClearInputLocked();
        s_virtualPadActive = false;
        std::memset(s_prevKeys, 0, sizeof(s_prevKeys));
        s_clientConnected = false;
        WakeAllConditionVariable(&s_frameCv);
        LeaveCriticalSection(&s_lock);

        if (s_stopEvent != nullptr)
            SetEvent(s_stopEvent);
        if (s_pipeThread != nullptr)
        {
            WaitForSingleObject(s_pipeThread, 2000);
            CloseHandle(s_pipeThread);
            s_pipeThread = nullptr;
        }
        if (s_stopEvent != nullptr)
        {
            CloseHandle(s_stopEvent);
            s_stopEvent = nullptr;
        }
        UpdateAppBackgroundKeepAlive(false);
        if (BotSpeedEnabled())
            ApplyGlobalSpeedGuarded(1.0f);
        s_installed = false;
    }

    void BotOnRoomTransition(int room, int entry)
    {
        if (!s_installed)
            return;
        EnterCriticalSection(&s_lock);
        s_lastTransitionRoom = room;
        s_lastTransitionEntry = entry;
        LeaveCriticalSection(&s_lock);
    }

    void BotOnRoomPhaseMain(void* phase, bool playable)
    {
        if (!s_installed || !BotEnabled())
            return;

        int32_t phaseState = biorand::GuardedOr<int32_t>(-1, [&]
        {
            return phase != nullptr ? ReadField<int32_t>(phase, kRoomPhaseMainState) : -1;
        });

        EnterCriticalSection(&s_lock);
        s_lastRoomPhaseState = phaseState;
        LeaveCriticalSection(&s_lock);

        if (playable)
        {
            TickInvincibility();
            DrainQueuedActions(true);
        }
        PublishSnapshot(kSnapshotFromRoomHook, phaseState, true);
    }

    void BotOnLateFrame()
    {
        if (!s_installed || !BotEnabled())
            return;

        EnterCriticalSection(&s_lock);
        bool keepBg = s_clientConnected || s_inputTtlRemaining > 0;
        bool virtualPad = s_virtualPadActive;
        bool pendingLoad = s_pendingLoadTransition;
        ULONGLONG loadMs = s_loadRequestedMs;
        bool speedEnabled = BotSpeedEnabled();
        float speed = s_speedMultiplier;
        int32_t roomState = s_lastRoomPhaseState;
        LeaveCriticalSection(&s_lock);

        UpdateAppBackgroundKeepAlive(keepBg);

        if (virtualPad)
            NudgePadHotplugGuarded();

        if (speedEnabled)
            ApplyGlobalSpeedGuarded(speed);

        if (pendingLoad)
        {
            bool stillPending = false;
            bool changeRequested = false;
            if (GetTickCount64() - loadMs > 15000)
                stillPending = false;
            else
                changeRequested = TryCompletePendingLoadGuarded(&stillPending) && !stillPending;
            if (!stillPending)
            {
                EnterCriticalSection(&s_lock);
                s_pendingLoadTransition = false;
                if (changeRequested)
                    MarkAreaChangeLocked();
                LeaveCriticalSection(&s_lock);
            }
        }

        DrainQueuedActions(false);

        // Release SkipMovie's Esc as soon as nothing is left to skip, so the rest of the tap cannot reach the
        // room (pause menu) or the title menu that follows the movie.
        EnterCriticalSection(&s_lock);
        bool skipTap = s_skipTapActive;
        LeaveCriticalSection(&s_lock);
        bool skipStillUseful = skipTap && CanSkipMovieNowGuarded();

        EnterCriticalSection(&s_lock);
        if (skipTap && !skipStillUseful && s_skipTapActive)
            ClearInputLocked();
        bool alreadyPublished = s_publishedInRoomThisFrame;
        s_publishedInRoomThisFrame = false;
        if (s_inputTtlRemaining > 0)
        {
            --s_inputTtlRemaining;
            if (s_inputTtlRemaining == 0)
                ClearInputLocked();
        }
        LeaveCriticalSection(&s_lock);

        if (alreadyPublished)
            PublishSnapshot(kSnapshotFromRoomHook | kSnapshotFromLateHook, roomState, false);
        else
            PublishSnapshot(kSnapshotFromLateHook, -1, true);
    }

    bool BotWantsInput()
    {
        if (!s_installed || !BotEnabled())
            return false;
        EnterCriticalSection(&s_lock);
        bool active = s_inputTtlRemaining > 0 &&
                      (s_input.flags & (kInputKeyboard | kInputPad | kInputSuppressHuman)) != 0;
        LeaveCriticalSection(&s_lock);
        return active;
    }

    bool BotHasVirtualPad(DWORD user)
    {
        if (!s_installed || !BotEnabled() || user != 0)
            return false;
        EnterCriticalSection(&s_lock);
        bool active = s_virtualPadActive;
        LeaveCriticalSection(&s_lock);
        return active;
    }

    bool BotApplyGetDeviceState(DWORD size, void* data, HRESULT& hr)
    {
        if (!s_installed || !BotEnabled() || data == nullptr)
            return false;

        EnterCriticalSection(&s_lock);
        bool active = s_inputTtlRemaining > 0;
        uint32_t flags = s_input.flags;
        uint8_t keys[256];
        if (active && (flags & kInputKeyboard) != 0)
            std::memcpy(keys, s_input.keys, sizeof(keys));
        else
            std::memset(keys, 0, sizeof(keys));
        LeaveCriticalSection(&s_lock);

        if (!active)
            return false;

        if ((flags & kInputSuppressHuman) != 0)
        {
            auto bytes = static_cast<uint8_t*>(data);
            if (size == 256 || size == 16 || size == 20)
                std::memset(data, 0, size);
            else if (size == 80 || size == 272)
            {
                std::memset(bytes + 32, 0xFF, 16);
                std::memset(bytes + 48, 0, size == 80 ? 32 : 128);
            }
        }

        if (size == 256 && (flags & kInputKeyboard) != 0)
        {
            auto bytes = static_cast<uint8_t*>(data);
            if (FAILED(hr))
                std::memset(bytes, 0, 256);
            for (int i = 0; i < 256; i++)
            {
                if (keys[i] != 0)
                    bytes[i] = 0x80;
            }
            hr = S_OK;
            return true;
        }
        return (flags & kInputSuppressHuman) != 0;
    }

    bool BotApplyGetDeviceData(DWORD objectSize, void* data, DWORD* count, DWORD flags, HRESULT& hr)
    {
        if (!s_installed || !BotEnabled() || count == nullptr)
            return false;

        EnterCriticalSection(&s_lock);
        bool active = s_inputTtlRemaining > 0;
        uint32_t inFlags = s_input.flags;
        bool hasPendingReleases = false;
        for (uint8_t k : s_prevKeys)
        {
            if (k != 0)
            {
                hasPendingReleases = true;
                break;
            }
        }
        if (!active && !hasPendingReleases)
        {
            LeaveCriticalSection(&s_lock);
            return false;
        }

        bool hasKb = active && (inFlags & kInputKeyboard) != 0;
        bool suppress = active && (inFlags & kInputSuppressHuman) != 0;
        uint8_t keys[256];
        if (hasKb)
            std::memcpy(keys, s_input.keys, sizeof(keys));
        else
            std::memset(keys, 0, sizeof(keys));

        DWORD cap = *count;
        if (suppress)
            *count = 0;

        if ((!hasKb && !hasPendingReleases) || (objectSize != 16 && objectSize != 20))
        {
            LeaveCriticalSection(&s_lock);
            if (suppress && FAILED(hr))
                hr = S_OK;
            return suppress;
        }

        if (FAILED(hr))
        {
            *count = 0;
            hr = S_OK;
        }

        DWORD baseCount = *count;
        DWORD written = 0;
        DWORD nowMs = GetTickCount();
        auto outBytes = static_cast<uint8_t*>(data);

        for (int i = 0; i < 256; i++)
        {
            bool curDown = keys[i] != 0;
            bool prevDown = s_prevKeys[i] != 0;
            if (curDown == prevDown)
                continue;

            if (outBytes == nullptr)
            {
                written++;
                continue;
            }
            if (baseCount + written >= cap)
                break;

            DiObjectDataHeader ev{};
            ev.dwOfs = static_cast<DWORD>(i);
            ev.dwData = curDown ? 0x80u : 0x00u;
            ev.dwTimeStamp = nowMs;
            ev.dwSequence = s_diSequence;
            s_diSequence = (s_diSequence + 1) & kDiSeqWrapMod;

            uint8_t* dst = outBytes + static_cast<size_t>(baseCount + written) * objectSize;
            std::memcpy(dst, &ev, sizeof(ev));
            if (objectSize == 20)
                std::memset(dst + sizeof(ev), 0, 4);

            if ((flags & kDigddPeek) == 0)
                s_prevKeys[i] = curDown ? 0x80 : 0;
            written++;
        }

        *count = baseCount + written;
        LeaveCriticalSection(&s_lock);
        return true;
    }

    bool BotApplyXInputGetState(DWORD user, void* xinputState, DWORD& result)
    {
        if (!s_installed || !BotEnabled() || xinputState == nullptr)
            return false;

        EnterCriticalSection(&s_lock);
        bool active = s_inputTtlRemaining > 0;
        bool virtualPad = s_virtualPadActive;
        uint32_t flags = s_input.flags;
        InputCommand cmd = s_input;
        bool injectPad = active && user == 0 && (flags & kInputPad) != 0;
        bool keepVirtualNeutral = !injectPad && user == 0 && virtualPad && result != ERROR_SUCCESS;

        XINPUT_GAMEPAD desired{};
        if (injectPad)
        {
            desired.wButtons = cmd.padButtons;
            desired.bLeftTrigger = cmd.leftTrigger;
            desired.bRightTrigger = cmd.rightTrigger;
            desired.sThumbLX = cmd.thumbLX;
            desired.sThumbLY = cmd.thumbLY;
            desired.sThumbRX = cmd.thumbRX;
            desired.sThumbRY = cmd.thumbRY;
        }

        DWORD packet = s_xinputPacket;
        if (injectPad || keepVirtualNeutral)
        {
            bool changed = s_prevGamepad.wButtons != desired.wButtons ||
                           s_prevGamepad.bLeftTrigger != desired.bLeftTrigger ||
                           s_prevGamepad.bRightTrigger != desired.bRightTrigger ||
                           s_prevGamepad.sThumbLX != desired.sThumbLX || s_prevGamepad.sThumbLY != desired.sThumbLY ||
                           s_prevGamepad.sThumbRX != desired.sThumbRX || s_prevGamepad.sThumbRY != desired.sThumbRY;
            if (changed)
            {
                s_prevGamepad = desired;
                packet = ++s_xinputPacket;
            }
        }
        LeaveCriticalSection(&s_lock);

        auto state = static_cast<XINPUT_STATE*>(xinputState);
        if (active && (flags & kInputSuppressHuman) != 0 && result == ERROR_SUCCESS)
            std::memset(&state->Gamepad, 0, sizeof(state->Gamepad));

        if (injectPad || keepVirtualNeutral)
        {
            result = ERROR_SUCCESS;
            state->dwPacketNumber = packet;
            state->Gamepad = desired;
            return true;
        }
        return active && (flags & kInputSuppressHuman) != 0;
    }

    bool BotApplyXInputGetCapabilities(DWORD user, DWORD /*flags*/, void* xinputCaps, DWORD& result)
    {
        if (!s_installed || !BotEnabled() || xinputCaps == nullptr || user != 0 || result == ERROR_SUCCESS)
            return false;

        EnterCriticalSection(&s_lock);
        bool virtualPad = s_virtualPadActive;
        LeaveCriticalSection(&s_lock);
        if (!virtualPad)
            return false;

        auto caps = static_cast<XINPUT_CAPABILITIES*>(xinputCaps);
        std::memset(caps, 0, sizeof(*caps));
        caps->Type = XINPUT_DEVTYPE_GAMEPAD;
        caps->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
        caps->Flags = 0;
        caps->Gamepad.wButtons = 0xFFFF;
        caps->Gamepad.bLeftTrigger = 0xFF;
        caps->Gamepad.bRightTrigger = 0xFF;
        caps->Gamepad.sThumbLX = 0x7FFF;
        caps->Gamepad.sThumbLY = 0x7FFF;
        caps->Gamepad.sThumbRX = 0x7FFF;
        caps->Gamepad.sThumbRY = 0x7FFF;
        result = ERROR_SUCCESS;
        return true;
    }
}
