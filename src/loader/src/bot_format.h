#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace biorand::bot
{
    inline constexpr char kPipeName[] = R"(\\.\pipe\biorand-re0-bot)";
    inline constexpr uint32_t kMagic = 0x544F4252u; // "RBOT" in little-endian wire order
    inline constexpr uint16_t kProtocolVersion = 1;

    inline constexpr size_t kFlagWordCount = 71;       // 0x11C bytes in sFlag+0x20
    inline constexpr size_t kMaxFlagCount = kFlagWordCount * 32; // 2,272 flag bits
    inline constexpr size_t kBagSlotCount = 6;
    inline constexpr size_t kMaxCharaUnits = 48;
    inline constexpr size_t kMaxPickups = 32;          // sItemPut capacity is 28

    inline constexpr uint32_t kDefaultInputTtlFrames = 4;
    inline constexpr uint32_t kMaxInputTtlFrames = 300;
    inline constexpr uint32_t kDefaultWaitTimeoutMs = 1000;
    inline constexpr uint32_t kMaxWaitTimeoutMs = 30000;
    inline constexpr int32_t kMinRoomId = 0;
    inline constexpr int32_t kMaxRoomId = 0xAE;
    inline constexpr int32_t kMaxSaveSlot = 19;
    inline constexpr float kMinSpeedMultiplier = 0.25f;
    inline constexpr float kMaxSpeedMultiplier = 8.0f;

    enum class MessageType : uint16_t
    {
        Ping = 1,
        GetSnapshot = 2,
        WaitNextFrame = 3,
        SetInput = 4,
        ClearInput = 5,
        DebugAction = 6,

        AckReply = 0x8001,
        SnapshotReply = 0x8002,
        ErrorReply = 0x80FF,
    };

    enum class Status : int32_t
    {
        Ok = 0,
        Timeout = 1,
        InvalidRequest = -1,
        QueueFull = -2,
        NotReady = -3,
        Rejected = -4,
        InternalError = -5,
    };

    enum SnapshotFlags : uint32_t
    {
        kSnapshotValid = 1u << 0,
        kSnapshotFromRoomHook = 1u << 1,
        kSnapshotFromLateHook = 1u << 2,
        kSnapshotInGameArea = 1u << 3,
        kSnapshotRoomPlayable = 1u << 4,
        kSnapshotRoomLoading = 1u << 5,
        kSnapshotPaused = 1u << 6,
        kSnapshotInputActive = 1u << 7,
        kSnapshotInvincible = 1u << 8,
        kSnapshotSpeedEnabled = 1u << 9,
    };

    enum class GameArea : int32_t
    {
        Unknown = 0,
        Startup = 1,
        Logo = 2,
        Title = 3,
        InGameStart = 4,
        Game = 5,
        Result = 6,
        Credit = 7,
        StaffRoll = 8,
        LeechHunterStartup = 9,
        LeechHunterTitle = 10,
    };

    enum InputFlags : uint32_t
    {
        kInputKeyboard = 1u << 0,
        kInputPad = 1u << 1,
        kInputSuppressHuman = 1u << 2,
        kInputClear = 1u << 3,
    };

    enum UnitStatusMask : uint32_t
    {
        kUnitStatusInvincible = 1u << 0,
    };

    enum DebugActionFlags : uint32_t
    {
        kDebugTeleportSetYaw = 1u << 0,
    };

    enum class DebugActionKind : uint32_t
    {
        WarpRoom = 1,           // i0 = roomId, i1 = entryIndex
        Teleport = 2,           // i0 = charIndex (-1=active,0=Rebecca,1=Billy), f0..f2 = x,y,z, f3 = yaw, flags&1 = setYaw
        GiveItem = 3,           // i0 = itemId, i1 = count, i2 = charIndex (-1=active,0=Rebecca,1=Billy)
        SetBagSlot = 4,         // i0 = charIndex (0|1), i1 = slot (0..5), i2 = itemId (0 removes), i3 = count
        EquipSlot = 5,          // i0 = charIndex (0|1), i1 = slot (-1..5)
        ClearBag = 6,           // i0 = charIndex (-1=active,0=Rebecca,1=Billy,2=both)
        SetFlag = 7,            // i0 = flagId (0..2271), i1 = value (0|1)
        SaveSlot = 8,           // i0 = slot (0..19)
        LoadSlot = 9,           // i0 = slot (0..19)
        SwitchCharacter = 10,   // i0 = target (-1=toggle,0=Rebecca,1=Billy)
        SetHp = 11,             // i0 = charIndex (-1=active,0=Rebecca,1=Billy), i1 = hp
        SetInvincible = 12,     // i0 = enabled (0|1)
        SetTeamMode = 13,       // i0 = follow (0=stay,1=follow)
        SetSpeedMultiplier = 14, // f0 = speed (0.25..8.0, requires bot_speed=1 in biorand-debug.ini)
        // 15 is CoopTest on the co-op branches.
        OpenItemBox = 16,        // no arguments: opens the item box screen (a seed with an item box)
        NewGame = 17,            // i0 = difficulty (0=Easy,1=Normal,2=Hard), i1 = NewGameFlags; title main menu or difficulty menu only
        SkipMovie = 18           // no arguments: taps Esc once while a movie, a skippable event, the logos or the title movie play
    };

    // DebugAction.i1 for NewGame.
    enum NewGameFlags : uint32_t
    {
        kNewGameDryRun = 1u << 0, // run every check on the game thread, log, but do not start the game
    };
    inline constexpr uint32_t kNewGameKnownFlags = kNewGameDryRun;
    inline constexpr int32_t kMaxDifficulty = 2;

    // Which title screen uGUITitle state (+0x27C) belongs to (Jan 28 2025 state graph, wiki Bot-Channel).
    enum class TitleScreen : int32_t
    {
        None = 0,       // not in the title area, or no title GUI
        Unknown = 1,    // title GUI present, state not classified
        Intro = 2,      // 0x00..0x05: loading and the title movie
        PressStart = 3, // 0x06..0x07: Start Game / Quit
        Notice = 4,     // 0x08..0x12: after Start Game, the save notice
        LoadDialog = 5, // 0x13..0x1E: reading the save file and its result dialogs
        MainMenu = 6,   // 0x1F (opening, "Load successful" dialog) and 0x20 (input)
        Difficulty = 7, // 0x21 (opening) and 0x22 (input)
        GameSetup = 8,  // 0x2E..0x31
        LoadGame = 9,   // 0x23..0x25
        Options = 10,   // 0x26..0x28
        Extras = 11,    // 0x29..0x2A, 0x32..0x37
        Exit = 12,      // 0x2B..0x2C
        Starting = 13,  // 0x38..0x3A: the Extras entry that starts a game
    };

    // uGUITitle states the NewGame action may commit from: the main menu and the difficulty menu waiting for input.
    inline constexpr int32_t kTitleStateMainMenuInput = 0x20;
    inline constexpr int32_t kTitleStateDifficultyInput = 0x22;
    inline constexpr int32_t kTitleStatePressStartInput = 0x07;
    inline constexpr int32_t kTitleStateMaxKnown = 0x3A;

    // Last NewGame outcome, reported in TitleInfo.newGameResult.
    enum class NewGameResult : uint8_t
    {
        None = 0,
        Queued = 1,
        Started = 2,   // sGameState set up and aInGameStart requested
        DryRunOk = 3,  // every check passed, nothing changed
        Failed = 4,    // the game-thread check failed (see the loader log)
    };

#pragma pack(push, 1)
    struct MessageHeader
    {
        uint32_t magic;
        uint16_t version;
        uint16_t type;
        uint32_t seq;
        uint32_t payloadSize;
    };

    struct SnapshotRequest
    {
        uint32_t afterFrame;
        uint32_t timeoutMs;
    };

    struct Ack
    {
        int32_t status;
        uint32_t frameNumber;
        uint32_t actionId;
        uint32_t reserved;
        char message[64];
    };

    struct InputCommand
    {
        uint32_t flags;
        uint32_t ttlFrames;
        uint8_t keys[256];
        uint16_t padButtons;
        uint8_t leftTrigger;
        uint8_t rightTrigger;
        int16_t thumbLX;
        int16_t thumbLY;
        int16_t thumbRX;
        int16_t thumbRY;
        uint32_t reserved;
    };

    struct DebugAction
    {
        uint32_t kind;
        uint32_t flags;
        int32_t i0;
        int32_t i1;
        int32_t i2;
        int32_t i3;
        float f0;
        float f1;
        float f2;
        float f3;
        uint32_t reserved0;
        uint32_t reserved1;
    };

    struct ItemSlot
    {
        int32_t itemId;
        int32_t count;
    };

    struct BagState
    {
        int32_t ownerCharId;
        ItemSlot slots[kBagSlotCount];
        int32_t personalId;
        int32_t personalCount;
        int32_t equippedSlot;
        uint32_t valid;
    };

    struct PlayerUnit
    {
        uint8_t present;
        uint8_t controlled;
        uint8_t poisoned;
        uint8_t dying;
        int32_t charId;
        int32_t hp;
        int32_t maxHp;
        int32_t arrangeSlot;
        uint32_t unitFlags;
        float posX;
        float posY;
        float posZ;
        float yaw;
        int32_t roomId;
        int32_t cameraCut;
        uint32_t statusMask;
        uint32_t reserved;
    };

    struct UiState
    {
        int32_t subMenuMode;
        int32_t messagePhase;
        int32_t messageGroup;
        int32_t messageId;
        int32_t choiceType;
        int32_t choiceCount;
        int32_t choiceCursor;
        int32_t inventoryCursor;
        int32_t partnerCursor;
        int32_t saveOp;
        int32_t saveSlot;
        uint32_t fadeColor;
        uint8_t messageVisible;
        uint8_t requestChoice;
        uint8_t onPersonal;
        uint8_t partnerOnPersonal;
        uint8_t inventoryOpen;
        uint8_t mapOpen;
        uint8_t fileOpen;
        uint8_t pauseOpen;
        uint8_t saveBusy;
        uint8_t doorActive;
        uint8_t movieActive;
        uint8_t eventActive;
        uint8_t eventSkippable;
        uint8_t deadActive;
        uint8_t fadeDone;
        uint8_t reserved;
    };

    struct CharaUnit
    {
        int16_t slotIndex;
        uint8_t valid;
        uint8_t isPlayer;
        int32_t charId;
        int32_t state;
        int32_t hp;
        float posX;
        float posY;
        float posZ;
        float yaw;
        uint32_t flags;
    };

    struct PickupItem
    {
        int16_t slotIndex;
        uint8_t valid;
        uint8_t hasWorldPos;
        int32_t itemId;
        int32_t amount;
        int32_t roomId;
        int32_t cameraCut;
        uint32_t putFlags;
        float posX;
        float posY;
        float posZ;
    };

    struct TitleInfo
    {
        int32_t screen;        // TitleScreen
        int32_t state;         // uGUITitle+0x27C, -1 without a title GUI
        int32_t cursor;        // PressStart: 0 = Start Game, 1 = Quit; MainMenu: +0x288; Difficulty: +0x2A0; else -1
        int32_t difficulty;    // sGameState+0x34 (0 = Easy, 1 = Normal, 2 = Hard), -1 without sGameState
        uint8_t newGameResult; // NewGameResult of the last NewGame action since launch; never reset
        uint8_t reserved[3];
    };

    struct Snapshot
    {
        uint32_t version;
        uint32_t frameNumber;
        uint32_t tickMs;
        uint32_t snapshotFlags;
        int32_t gameArea;
        int32_t gamePhase;
        int32_t roomPhaseState;
        int32_t pendingPhase;
        int32_t stageIndex;
        int32_t roomId;
        int32_t loadedRoomId;
        int32_t entryIndex;
        int32_t cameraCut;
        int32_t controlledChar;
        int32_t teamMode;
        float speedMultiplier;
        uint32_t charaCount;
        uint32_t pickupCount;
        uint32_t inputTtlRemaining;
        int32_t baseRoomId;
        char sceneCode[8];
        PlayerUnit units[2];
        BagState bags[2];
        UiState ui;
        uint32_t flagWords[kFlagWordCount];
        CharaUnit charas[kMaxCharaUnits];
        PickupItem pickups[kMaxPickups];
        TitleInfo title; // appended for #171; loaders before it send the first kLegacySnapshotSize bytes only
    };
#pragma pack(pop)

    // Snapshot size before TitleInfo was appended. Clients accept any payload of at least this size and
    // treat a missing TitleInfo as TitleScreen::None.
    inline constexpr size_t kLegacySnapshotSize = 3564;

    static_assert(sizeof(MessageHeader) == 16, "MessageHeader size mismatch");
    static_assert(sizeof(SnapshotRequest) == 8, "SnapshotRequest size mismatch");
    static_assert(sizeof(Ack) == 80, "Ack size mismatch");
    static_assert(sizeof(InputCommand) == 280, "InputCommand size mismatch");
    static_assert(sizeof(DebugAction) == 48, "DebugAction size mismatch");
    static_assert(sizeof(ItemSlot) == 8, "ItemSlot size mismatch");
    static_assert(sizeof(BagState) == 68, "BagState size mismatch");
    static_assert(sizeof(PlayerUnit) == 56, "PlayerUnit size mismatch");
    static_assert(sizeof(UiState) == 64, "UiState size mismatch");
    static_assert(sizeof(CharaUnit) == 36, "CharaUnit size mismatch");
    static_assert(sizeof(PickupItem) == 36, "PickupItem size mismatch");
    static_assert(sizeof(TitleInfo) == 20, "TitleInfo size mismatch");
    static_assert(sizeof(Snapshot) == 3584, "Snapshot size mismatch");
    static_assert(offsetof(Snapshot, title) == kLegacySnapshotSize, "Snapshot.title offset mismatch");

    static_assert(offsetof(Snapshot, baseRoomId) == 76, "Snapshot.baseRoomId offset mismatch");
    static_assert(offsetof(Snapshot, sceneCode) == 80, "Snapshot.sceneCode offset mismatch");
    static_assert(offsetof(Snapshot, units) == 88, "Snapshot.units offset mismatch");
    static_assert(offsetof(Snapshot, bags) == 200, "Snapshot.bags offset mismatch");
    static_assert(offsetof(Snapshot, ui) == 336, "Snapshot.ui offset mismatch");
    static_assert(offsetof(Snapshot, flagWords) == 400, "Snapshot.flagWords offset mismatch");
    static_assert(offsetof(Snapshot, charas) == 684, "Snapshot.charas offset mismatch");
    static_assert(offsetof(Snapshot, pickups) == 2412, "Snapshot.pickups offset mismatch");

    struct BotIniConfig
    {
        bool botEnabled = false;
        bool speedEnabled = false;
        float initialSpeed = 1.0f;
    };

    inline bool EqualsIgnoreCase(const char* a, const char* b)
    {
        if (a == nullptr || b == nullptr)
            return false;
        for (; *a != '\0' && *b != '\0'; ++a, ++b)
        {
            unsigned char ca = static_cast<unsigned char>(*a);
            unsigned char cb = static_cast<unsigned char>(*b);
            if (ca >= 'A' && ca <= 'Z')
                ca = static_cast<unsigned char>(ca + ('a' - 'A'));
            if (cb >= 'A' && cb <= 'Z')
                cb = static_cast<unsigned char>(cb + ('a' - 'A'));
            if (ca != cb)
                return false;
        }
        return *a == '\0' && *b == '\0';
    }

    inline bool ParseBoolValue(const char* value, bool* out)
    {
        if (value == nullptr || out == nullptr)
            return false;
        if (EqualsIgnoreCase(value, "1") || EqualsIgnoreCase(value, "true") || EqualsIgnoreCase(value, "yes"))
        {
            *out = true;
            return true;
        }
        if (EqualsIgnoreCase(value, "0") || EqualsIgnoreCase(value, "false") || EqualsIgnoreCase(value, "no"))
        {
            *out = false;
            return true;
        }
        return false;
    }

    inline bool ParseBotIniOption(const char* key, const char* value, BotIniConfig& config)
    {
        if (key == nullptr || value == nullptr)
            return false;
        if (EqualsIgnoreCase(key, "bot"))
        {
            bool b = false;
            if (ParseBoolValue(value, &b))
                config.botEnabled = b;
            return true;
        }
        if (EqualsIgnoreCase(key, "bot_speed"))
        {
            // "0"/"false" disables; "1"/"true" enables at 1.0x; or a float multiplier ("2.0") enables.
            bool b = false;
            if (ParseBoolValue(value, &b))
            {
                config.speedEnabled = b;
                config.initialSpeed = 1.0f;
                return true;
            }
            char* end = nullptr;
            double v = std::strtod(value, &end);
            if (end != value && *end == '\0' && v >= kMinSpeedMultiplier && v <= kMaxSpeedMultiplier)
            {
                config.speedEnabled = true;
                config.initialSpeed = static_cast<float>(v);
            }
            return true;
        }
        return false;
    }

    inline size_t ExpectedRequestPayloadSize(MessageType type)
    {
        switch (type)
        {
        case MessageType::Ping:
        case MessageType::GetSnapshot:
        case MessageType::ClearInput:
            return 0;
        case MessageType::WaitNextFrame:
            return sizeof(SnapshotRequest);
        case MessageType::SetInput:
            return sizeof(InputCommand);
        case MessageType::DebugAction:
            return sizeof(DebugAction);
        default:
            return SIZE_MAX;
        }
    }

    inline bool ValidateRequestHeader(const MessageHeader& header)
    {
        if (header.magic != kMagic || header.version != kProtocolVersion)
            return false;
        auto type = static_cast<MessageType>(header.type);
        size_t expected = ExpectedRequestPayloadSize(type);
        if (expected == SIZE_MAX)
            return false;
        if (type == MessageType::GetSnapshot)
            return header.payloadSize == 0 || header.payloadSize == sizeof(SnapshotRequest);
        return header.payloadSize == expected;
    }

    inline bool ValidateInputCommand(const InputCommand& cmd, uint32_t& effectiveTtl)
    {
        if ((cmd.flags & kInputClear) != 0)
        {
            effectiveTtl = 0;
            return true;
        }
        if (cmd.ttlFrames > kMaxInputTtlFrames)
            return false;
        effectiveTtl = cmd.ttlFrames == 0 ? kDefaultInputTtlFrames : cmd.ttlFrames;
        return true;
    }

    inline bool ValidateDebugAction(const DebugAction& action, bool speedMultiplierEnabled)
    {
        switch (static_cast<DebugActionKind>(action.kind))
        {
        case DebugActionKind::WarpRoom:
            return action.i0 >= kMinRoomId && action.i0 <= kMaxRoomId && action.i1 >= 0 && action.i1 <= 64;
        case DebugActionKind::Teleport:
            return action.i0 >= -1 && action.i0 <= 1 &&
                   std::isfinite(action.f0) && std::isfinite(action.f1) &&
                   std::isfinite(action.f2) &&
                   ((action.flags & kDebugTeleportSetYaw) == 0 || std::isfinite(action.f3));
        case DebugActionKind::GiveItem:
            return action.i0 > 0 && action.i0 < 256 && action.i1 > 0 && action.i1 <= 999 &&
                   action.i2 >= -1 && action.i2 <= 1;
        case DebugActionKind::SetBagSlot:
            return action.i0 >= 0 && action.i0 <= 1 && action.i1 >= 0 &&
                   action.i1 < static_cast<int32_t>(kBagSlotCount) &&
                   action.i2 >= 0 && action.i2 < 256 && action.i3 >= 0 && action.i3 <= 999;
        case DebugActionKind::EquipSlot:
            return action.i0 >= 0 && action.i0 <= 1 && action.i1 >= -1 &&
                   action.i1 < static_cast<int32_t>(kBagSlotCount);
        case DebugActionKind::ClearBag:
            return action.i0 >= -1 && action.i0 <= 2;
        case DebugActionKind::SetFlag:
            return action.i0 >= 0 && action.i0 < static_cast<int32_t>(kMaxFlagCount) &&
                   (action.i1 == 0 || action.i1 == 1);
        case DebugActionKind::SaveSlot:
        case DebugActionKind::LoadSlot:
            return action.i0 >= 0 && action.i0 <= kMaxSaveSlot;
        case DebugActionKind::SwitchCharacter:
            return action.i0 >= -1 && action.i0 <= 1;
        case DebugActionKind::SetHp:
            return action.i0 >= -1 && action.i0 <= 1 && action.i1 >= 0 && action.i1 <= 9999;
        case DebugActionKind::SetInvincible:
            return action.i0 == 0 || action.i0 == 1;
        case DebugActionKind::SetTeamMode:
            return action.i0 == 0 || action.i0 == 1;
        case DebugActionKind::OpenItemBox:
        case DebugActionKind::SkipMovie:
            return true;
        case DebugActionKind::NewGame:
            return action.i0 >= 0 && action.i0 <= kMaxDifficulty &&
                   (static_cast<uint32_t>(action.i1) & ~kNewGameKnownFlags) == 0;
        case DebugActionKind::SetSpeedMultiplier:
            return speedMultiplierEnabled &&
                   action.f0 >= kMinSpeedMultiplier && action.f0 <= kMaxSpeedMultiplier;
        default:
            return false;
        }
    }

    inline TitleScreen ClassifyTitleState(int32_t state)
    {
        if (state < 0 || state > kTitleStateMaxKnown)
            return TitleScreen::Unknown;
        if (state <= 0x05)
            return TitleScreen::Intro;
        if (state <= 0x07)
            return TitleScreen::PressStart;
        if (state == 0x0A)
            return TitleScreen::Unknown; // no writer found; its handler returns to 0x06
        if (state <= 0x12)
            return TitleScreen::Notice;
        if (state <= 0x1E)
            return TitleScreen::LoadDialog;
        if (state <= 0x20)
            return TitleScreen::MainMenu;
        if (state <= 0x22)
            return TitleScreen::Difficulty;
        if (state <= 0x25)
            return TitleScreen::LoadGame;
        if (state <= 0x28)
            return TitleScreen::Options;
        if (state <= 0x2A)
            return TitleScreen::Extras;
        if (state <= 0x2C)
            return TitleScreen::Exit;
        if (state == 0x2D)
            return TitleScreen::Unknown; // no writer found; its handler returns to 0x1F
        if (state <= 0x31)
            return TitleScreen::GameSetup;
        if (state <= 0x37)
            return TitleScreen::Extras;
        return TitleScreen::Starting;
    }

    // NewGame commits only where the title itself waits for menu input after the save file was read
    // (states 0x13..0x1E): starting earlier would leave the save manager's slots unread.
    inline bool TitleStateAllowsNewGame(int32_t state)
    {
        return state == kTitleStateMainMenuInput || state == kTitleStateDifficultyInput;
    }

    // Why the pipe thread (or the game thread) refuses a NewGame / LoadSlot at the title.
    enum class TitleAdmission : uint8_t
    {
        Ok = 0,
        NewGameQueued,  // a NewGame is queued and not yet run
        AreaChange,     // an area change this channel requested has not shown up in a snapshot yet
        LoadPending,    // a LoadSlot transition is in progress
        NotAtMainMenu,  // not at the title, or the title is not waiting at state 0x20 / 0x22
    };

    // NewGame admission, in this order: queued, area change in flight, load pending, then where the title is.
    inline TitleAdmission AdmitNewGame(int32_t gameArea, int32_t titleState, bool newGameQueued,
                                       bool areaChangeInFlight, bool loadPending)
    {
        if (newGameQueued)
            return TitleAdmission::NewGameQueued;
        if (areaChangeInFlight)
            return TitleAdmission::AreaChange;
        if (loadPending)
            return TitleAdmission::LoadPending;
        if (gameArea != static_cast<int32_t>(GameArea::Title) || !TitleStateAllowsNewGame(titleState))
            return TitleAdmission::NotAtMainMenu;
        return TitleAdmission::Ok;
    }

    // LoadSlot admission: refused while a NewGame is queued or an area change is in flight.
    inline TitleAdmission AdmitLoadSlot(bool newGameQueued, bool areaChangeInFlight)
    {
        if (newGameQueued)
            return TitleAdmission::NewGameQueued;
        if (areaChangeInFlight)
            return TitleAdmission::AreaChange;
        return TitleAdmission::Ok;
    }

    // SkipMovie only taps Esc where Esc skips something: the logos, the title movie, a movie phase (12)
    // in game, or an event that sEventDemo marks skippable. Never in a playable room (Esc opens a menu there).
    inline bool CanSkipMovie(GameArea area, int32_t gamePhase, bool eventActive, bool eventSkippable,
                             TitleScreen titleScreen)
    {
        constexpr int32_t kMoviePhase = 12;
        switch (area)
        {
        case GameArea::Logo:
            return true;
        case GameArea::Title:
            return titleScreen == TitleScreen::Intro;
        case GameArea::InGameStart:
        case GameArea::Game:
            return gamePhase == kMoviePhase || (eventActive && eventSkippable);
        default:
            return false;
        }
    }

    inline bool GetSnapshotFlag(const Snapshot& snapshot, size_t flagId)
    {
        if (flagId >= kMaxFlagCount)
            return false;
        size_t word = flagId >> 5;
        uint32_t bit = 1u << (flagId & 31u);
        return (snapshot.flagWords[word] & bit) != 0;
    }

    inline void SetSnapshotFlag(Snapshot& snapshot, size_t flagId, bool value)
    {
        if (flagId >= kMaxFlagCount)
            return;
        size_t word = flagId >> 5;
        uint32_t bit = 1u << (flagId & 31u);
        if (value)
            snapshot.flagWords[word] |= bit;
        else
            snapshot.flagWords[word] &= ~bit;
    }
}
