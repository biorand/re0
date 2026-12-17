#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace enhanced::bot
{
    inline constexpr char kPipeName[] = R"(\\.\pipe\re0-enhanced-bot)";
    inline constexpr uint32_t kMagic = 0x544F4252u; // "RBOT" in little-endian wire order
    inline constexpr uint16_t kProtocolVersion = 1;

    inline constexpr size_t kFlagWordCount = 71;       // 0x11C bytes in sFlagManager+0x20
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
        SetSpeedMultiplier = 14, // f0 = speed (0.25..8.0, requires bot_speed=1 in enhanced-debug.ini)
        CoopTest = 15,           // i0 = test: 1 story: drop the other player's trigger replays for i1 ms; 2 net: simulate
                                 // i1 ms delay +- i2 ms jitter, i3/100 % loss (flags&1 reorder); 3 net: cut the link
                                 // both ways for i1 ms; 4 net: end the connection now; 5 sync: drop the test item here;
                                 // 6 story: skip the current event / movie / opening here (a skip vote during a synced
                                 // event, else Esc through the story's injection; i1=1: always the injection);
                                 // 7 menu: inventory / map pause policy i1 (0 co-op rule, 1 always, 2 never);
                                 // 8 enemy: the nearest enemy hits i1 (0 the other player's puppet, 1 our player)
                                 // with hit group i2, index i3 (pl_damage.inl's table);
                                 // 9 invite: a join request as Steam's callback 333 delivers it (#176): lobby
                                 // = i1 | i2 << 32, friend = i3 (0 = unknown); 10 invite: answer the open
                                 // Yes/No (i1 1 Yes, 2 No); 11 title: a New Game at once from an idle title
                                 // screen, difficulty i1; 12 invite: the join freeze by itself (i1 1 on, 0 off; 2/3 the room hold alone on/off);
                                 // 13 invite: Steam's invite dialog for our lobby (only the bot opens it);
                                 // 14 sync: the guest's resync, as its F5 menu asks (the host captures its game);
                                 // 15 door: door skip mode i1 (0 off, 1 always, 2 press, -1 as at start-up)
                                 // 16 enemy: our player hits enemy arrange slot i1 (-1 the nearest) with weapon id
                                 // i2 (HitInfo), level i3 (flags&1 melee, flags>>8 & 0xFF the height above it, 0 = 100), through the enemy's +0x8C
                                 // 17 test: our player's HP back to i2 whenever it is below i1 (each playable frame; 0 0 off),
                                 // i3 1: it struggles (keys mashed) while in a damage state (a dog's pin)
                                 // 18 test: enemy arrange slot i1 of our room moved i2 units up (the fall guard's test)
                                 // 19 story: trigger i1 of our room starts as if its condition fired (an examine or item use,
                                 // through the co-op trigger hook: the authority decides and sends it)
                                 // 24 test: the single-player zap (control to the other character in this room; no session)
                                 // 25 test: the hand-back reload's title counts as busy for i1 ms (its give-up)
                                 // 30 test: the switch-character button held for i1 ms as if pressed (hold to swap; 0 lets go)
                                 // 41 effects: our player wears the weapon of item i1; 42 test: the F5 debug menu open (i1 1)
                                 // or closed (0), as F5 does without the keyboard focus
                                 // 43 test: DirectInput key i1 pressed through the story's injection (state and buffered
                                 // data: the inventory's command lists read the buffered data)
                                 // 44 test: the open item box: the controlled character's bag slot i1 into it, or
                                 // (0x100 + slot) its view slot into the bag (one-slot items; co-op box sync)
                                 // 45 test: the options save (op 3, slot 0x15) as leaving the Options list starts it
                                 // 46 test: the item box opened as a box's save point opens it in co-op: the lock first
                                 // (box_sync.h BoxLock; refused with a note while the other player has the box)
                                 // 47 test: op 1, a new empty save file (a whole-file write), only with save_file=
                                 // 49 test: the host's record capture counts as busy for i1 ms (its save manager busy:
                                 // the retry of the guest's ask, review S2)
        OpenItemBox = 16,        // no arguments: opens the item box screen (a mod with an item box)
        // 17 and 18 are NewGame and SkipMovie (#171).
        AudioTest = 19,          // i0 = 0 report, 1 make the sound output again on Windows' default device, 2 on
                                 // XAudio2 device i1. Answered at once: the ack's message is the state (audio.cpp)
        SaveGame = 20,           // no arguments: the debug menu's Save game (the save screen, no Ink Ribbon). Refused
                                 // at once with the reason when saving makes no sense (title, door, event, game over)
        LoaderTest = 21,         // the pause menu and the reload after a death (deathreload.cpp): i0 = 0 report (the
                                 // ack's message), 1 start the game over for the controlled player (queued: playable
                                 // room), 2 load slot i1 (0..19) from the title through the reload's path, 3 forget
                                 // the tracked slot (as a new game)
        DisplayTest = 22         // full screen and Alt (display.cpp), answered at once: i0 = 0 report the window, 1 post
                                 // Alt+Enter to it, 2 post Alt alone, 3 post SC_KEYMENU (i1 its key), 4 the Fullscreen
                                 // setting (i1 0 borderless, 1 exclusive), 5 report the monitor, picture and menu mode,
                                 // 6 the game's ScreenToClient on the screen point i1 = x | y << 16 (the mouse's mapping)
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
    };
#pragma pack(pop)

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
    static_assert(sizeof(Snapshot) == 3564, "Snapshot size mismatch");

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
        // Pipe name without the \\.\pipe\ prefix (bot_pipe=), so several game instances on one PC
        // each get their own channel. Default kPipeName's "re0-enhanced-bot".
        char pipeName[64] = "re0-enhanced-bot";
    };

    // A pipe name for bot_pipe=: 1-63 characters from [A-Za-z0-9._-].
    inline bool IsValidPipeName(const char* value)
    {
        if (value == nullptr || *value == '\0')
            return false;
        size_t n = 0;
        for (const char* p = value; *p != '\0'; ++p, ++n)
        {
            char c = *p;
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                      c == '_' || c == '-';
            if (!ok || n >= 63)
                return false;
        }
        return true;
    }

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
        if (EqualsIgnoreCase(key, "bot_pipe"))
        {
            if (IsValidPipeName(value))
            {
                size_t i = 0;
                for (; value[i] != '\0' && i + 1 < sizeof(config.pipeName); i++)
                    config.pipeName[i] = value[i];
                config.pipeName[i] = '\0';
            }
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
        case DebugActionKind::SaveGame:
            return true;
        case DebugActionKind::LoaderTest:
            return (action.i0 >= 0 && action.i0 <= 3 && action.i0 != 2) ||
                   (action.i0 == 2 && action.i1 >= 0 && action.i1 <= kMaxSaveSlot);
        case DebugActionKind::AudioTest:
            return (action.i0 >= 0 && action.i0 <= 1) || (action.i0 == 2 && action.i1 >= 0 && action.i1 < 64);
        case DebugActionKind::DisplayTest:
            return (action.i0 >= 0 && action.i0 <= 6 && action.i0 != 3 && action.i0 != 4) ||
                   (action.i0 == 3 && action.i1 >= 0 && action.i1 < 256) || (action.i0 == 4 && (action.i1 == 0 || action.i1 == 1));
        case DebugActionKind::SetSpeedMultiplier:
            return speedMultiplierEnabled &&
                   action.f0 >= kMinSpeedMultiplier && action.f0 <= kMaxSpeedMultiplier;
        case DebugActionKind::CoopTest:
            switch (action.i0)
            {
            case 1: // story: drop replays for i1 ms
            case 3: // net: cut the link for i1 ms (0 ends a cut)
                return action.i1 >= 0 && action.i1 <= 600000;
            case 2: // net: delay, jitter (ms), loss (1/100 %)
                return action.i1 >= 0 && action.i1 <= 5000 && action.i2 >= 0 && action.i2 <= 5000 && action.i3 >= 0 &&
                       action.i3 <= 10000;
            case 4: // net: end the connection
            case 5: // sync: drop the test item at the player (the F5 menu's drop test)
                return true;
            case 6: // story: skip (i1 = 1 forces the Esc injection)
                return action.i1 == 0 || action.i1 == 1;
            case 7: // menu pause policy
                return action.i1 >= 0 && action.i1 <= 2;
            case 8: // enemy test hit: target, group, index
                return (action.i1 == 0 || action.i1 == 1) && action.i2 >= 0 && action.i2 <= 3 && action.i3 >= 0 && action.i3 < 16;
            case 9: // invite: a join request (any lobby id)
                return action.i1 != 0 || action.i2 != 0;
            case 10: // invite: answer the Yes/No
                return action.i1 == 1 || action.i1 == 2;
            case 11: // title: New Game at once, difficulty
                return action.i1 >= 0 && action.i1 <= 2;
            case 12: // the join freeze: 1 on, 0 off; the room hold alone: 2 on, 3 off
                return action.i1 >= 0 && action.i1 <= 3;
            case 13: // Steam's invite dialog
            case 14: // sync: the guest's resync (the F5 menu's item)
                return true;
            case 15: // door skip mode: 0 off, 1 always, 2 press, -1 as at start-up
                return action.i1 >= -1 && action.i1 <= 2;
            case 16: // enemy test shot: arrange slot (-1 the nearest), weapon id, level
                return action.i1 >= -1 && action.i1 < 1256 && action.i2 >= 0 && action.i2 < 0x40 && action.i3 >= 0 && action.i3 <= 3;
            case 17: // keep our player's HP: below i1 it goes back to i2 every playable frame (0 0 off); i3 1: struggle
                return action.i1 >= 0 && action.i1 <= 9999 && action.i2 >= 0 && action.i2 <= 9999 && (action.i3 == 0 || action.i3 == 1);
            case 18: // move enemy arrange slot i1 of our room i2 units up (the fall guard's test)
                return action.i1 >= 0 && action.i1 < 1256 && action.i2 >= -100000 && action.i2 <= 100000;
            case 19: // story: start trigger i1 of our room as if its condition fired (through the co-op trigger hook)
                return action.i1 >= 0 && action.i1 < 255;
            case 24: // the single-player zap
                return true;
            case 25: // the hand-back reload: its title counts as busy for i1 ms (the give-up test)
            case 49: // the host's record capture counts as busy for i1 ms
                return action.i1 >= 0 && action.i1 <= 300000;
            case 54: // native trade: own grid slot i1 and partner grid slot i2
                return action.i1 >= 0 && action.i1 < 6 && action.i2 >= 0 && action.i2 < 6;
            case 55: // select the controlled character's costume i1
                return action.i1 >= 0 && action.i1 < 255;
            case 30: // hold to swap: the switch-character button held for i1 ms (0 lets go)
                return action.i1 >= 0 && action.i1 <= 60000;
            case 61: // spectate the other player wherever it is (coop.h SpectateStart, i2 1: a "Waiting for" label), i1 0 stops
                return (action.i1 == 0 || action.i1 == 1) && (action.i2 == 0 || action.i2 == 1);
            case 41: // our player equips item i1 as the inventory does (i2 of it added first when it isn't in the bag)
                return action.i1 > 0 && action.i1 < 256 && action.i2 >= 0 && action.i2 <= 999;
            case 42: // the F5 debug menu open (1) or closed (0), without the keyboard focus
                return action.i1 == 0 || action.i1 == 1;
            case 43: // DirectInput key i1 through the story's injection (the keyboard state and its buffered data)
                return action.i1 > 0 && action.i1 <= 0xFF;
            case 45: // the options save (op 3, slot 0x15), as the Options list starts it
            case 46: // the item box through the co-op lock
            case 47: // op 1 (save_file= only): the blank-mirror guard's test
            case 48: // this game goes to the title screen (as Quit Game: the restart markers' test)
                return true;
            case 44: // the open item box: bag slot i1 into it, or (0x100 + slot) its view slot into the bag
                return (action.i1 >= 0 && action.i1 < 6) || (action.i1 >= 0x100 && action.i1 < 0x106);
            default:
                return false;
            }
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
