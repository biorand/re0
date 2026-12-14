// Co-op M2 (issue #139): shared world state in game. Drives sync::SyncSession (sync_session.h)
// from the game: flags, bags, floor items (pickups/drops), room node lists with ownership
// hand-offs, desync detection, and the join snapshot / hard resync (the host's save record loaded
// on the guest). Only with role= and sync on (the session default). Log prefix "coop: sync".
//
// Threading: everything runs on the game thread. Sync messages are queued by OnLateFrame (every
// frame) and applied only on playable frames (cRoomPhaseMain::update), where the local diff also
// runs, so remote ops are always applied before the next diff (no echo).
//
// Game addresses (Jan 28 2025 build), see the Co-op wiki page "M2: shared state".

#include "../coop/coop.h"
#include "../coop/combat_format.h"
#include "../coop/invite.h"
#include "../coop/caption_sync.h"
#include "../coop/newgame_sync.h"
#include "../coop/sync_session.h"
#include "../coop/transport.h"
#include "../guard.h"
#include "../hook.h"
#include "../loader.h"
#include "../log.h"

#include <cstdarg>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <vector>

namespace enhanced::coop
{
    void* __fastcall Hook_ItemPut(void* self, void* edx, int32_t* item, float* pos, float* rot);
    void __fastcall Hook_TitleUpdate(uint8_t* title);
}

namespace
{
    namespace sync = enhanced::coop::sync;
    namespace net = enhanced::coop::net;
    namespace combat = enhanced::coop::combat;
    using enhanced::coop::PlayerCharacter;

    constexpr uintptr_t kFlagManager = 0xDCC014;     // sFlag*
    constexpr size_t kFlagBits = 0x20;               // u32[0x47]
    constexpr uintptr_t kSetFlag = 0x59BD50;         // __thiscall(sFlag*, u32 id, u32 val), ret 8 (side effects)
    constexpr uintptr_t kSetFlagRaw = 0x59CD20;      // __thiscall(sFlag*, u16 id, u32 val), ret 8 (bit only)
    constexpr uintptr_t kSetEnemyFlag = 0x59C320;    // __thiscall(sFlag*, u32 id, u32 val) -> bool done, ret 8 (loads first)
    constexpr uintptr_t kBgmManager = 0xDD20A0;      // ecx of the BGM refresh (SetBGMFlag op 0x577E5C)
    constexpr uintptr_t kBgmRefresh = 0x643490;      // __thiscall(bgm*)
    constexpr uintptr_t kItemManager = 0xDCBF44;     // sItem*
    constexpr size_t kBagBase = 0x20;                // Bag[2] (0x40 each): Rebecca, Billy
    constexpr size_t kBagByte = 0xA0;                // u8 per character
    constexpr uintptr_t kBagRemoveItem = 0x4DB910;   // __thiscall(Bag*, id, count) -> slot or -1, ret 8
    constexpr uintptr_t kBagAddItem = 0x4DB4C0;      // __thiscall(Bag*, id, count) -> slot, 7 (file), -1 full, ret 8
    constexpr uintptr_t kArrange = 0xDCC010;         // sArrange*
    constexpr size_t kArrangeFreeLoc = 0x24FA4;      // free list head (i32 slot, linked through node +0x00)
    constexpr size_t kArrangeFreeFix = 0x24FA8;      // free list head of the slots from 1000
    constexpr size_t kArrangeLoctblCount = 0x24FAC;  // first dynamic slot (0x410130)
    constexpr uintptr_t kArrangeAlloc = 0x40FB10;    // __thiscall(sArrange*, room) -> slot or -1, ret 4
    constexpr uintptr_t kItemPickup = 0x4DE730;      // __thiscall(?, uItem*), ret 4: takes the item off the floor
    constexpr uintptr_t kItemPickupSites[] = {0x5D85C6, 0x5D8CB0, 0x5E67A0, 0x5E69B8};
    constexpr uintptr_t kItemPut = 0x4DE500;         // __thiscall(sItemPut*, Item*, float* pos, float* rot) -> uItem*, ret 0xC
    constexpr uintptr_t kItemPutSites[] = {0x5E4B84, 0x581B53};
    constexpr uintptr_t kItemVtable = 0xCC7CE0;      // uItem
    constexpr int32_t kDropTestItem = 38;             // F5 drop test (what B picked up in sh02)
    constexpr size_t kUnitArrangeSlot = 0xFF0;       // i32
    constexpr size_t kUnitScene = 0xFF4;             // cScene*
    constexpr size_t kUnitHealth = 0x1030;
    constexpr size_t kSceneRoom = 0x0C;
    constexpr uintptr_t kGameChara = 0xDCC0D0;       // sGameChara*: units at +0x2C, stride 0x10, 90 entries
    constexpr uintptr_t kSceneInfo = 0xDCBF40;       // sSceneInfo*
    constexpr size_t kSceneSlots = 0x2DC70;          // cScene*[4]
    constexpr uintptr_t kStoreScenes = 0x61D460;     // __thiscall(sSceneInfo*, 1): live units -> sArrange (as a save does)
    constexpr uintptr_t kPlayerManager = 0xDCBF3C;
    constexpr size_t kPlayerControlled = 0x2C;
    constexpr size_t kPlayerPartner = 0x3C;
    constexpr uintptr_t kBillyVtMain = 0xCCF5A0, kBillyVtDemo = 0xCCFA50;
    // Save records.
    constexpr uintptr_t kSaveManager = 0xDCC018;     // sSaveManager*
    constexpr size_t kSaveManagerObj = 0x20;         // cSaveManager*
    constexpr size_t kSaveManagerSlot = 0x24;        // i32 slot applySlot (0x613C90) loads
    constexpr size_t kSaveOp = 0x04, kSaveBusy = 0x08;
    constexpr size_t kSaveRecords = 0xC8;            // 20 x 0x1C850
    constexpr size_t kSaveMirror = 0x23A7C8;         // file mirror, 20 x 0x1C850
    constexpr size_t kRecordSize = 0x1C850;
    constexpr uintptr_t kCapture = 0x6136D0;         // __thiscall(cSaveManager*, slot), ret 4
    constexpr uintptr_t kApplyRecord = 0x6127D0;     // __thiscall(cSaveManager*, slot), ret 4: mirror -> game
    constexpr uintptr_t kGameStateRestore = 0x59D530; // __thiscall(sGameState*, bool), ret 4 (title Load Game)
    constexpr uintptr_t kAreaTitleDti = 0xDCC140;
    constexpr uintptr_t kGameState = 0xDCBE9C;
    constexpr uintptr_t kGameStateSetMode = 0xA891F0; // __thiscall(sGameState*, mode), ret 4
    constexpr size_t kGameStateDifficulty = 0x34;     // i32 0 Easy, 1 Normal, 2 Hard (title state 0x22, 0x5EC810)
    constexpr size_t kGameStateMode = 0x74;           // i32 the start mode aInGameStart runs (0x81BED0): 0 new game, 1 load
    constexpr uintptr_t kArea = 0xE2D8C0;            // sArea*
    constexpr size_t kAreaCount = 0x3824, kAreaArray = 0x382C;
    constexpr size_t kAreaChangeAreaSlot = 0x28 / 4;
    constexpr uintptr_t kAreaGameStartDti = 0xDCBFE4;
    constexpr uintptr_t kAreaVtTitle = 0xCB5DA0, kAreaVtInGameStart = 0xCB5A68, kAreaVtGame = 0xCB5968;

    using SetFlagFn = void(__thiscall*)(void* flags, uint32_t id, uint32_t value);
    using SetEnemyFlagFn = uint32_t(__thiscall*)(void* flags, uint32_t id, uint32_t value);
    using ThisFn = void(__thiscall*)(void* self);
    using BagRemoveFn = int(__thiscall*)(void* bag, int id, int count);
    using BagAddFn = int(__thiscall*)(void* bag, int id, int count);
    using AllocFn = int(__thiscall*)(void* arrange, int room);
    using PickupFn = void(__thiscall*)(void* self, void* unit);
    using PutFn = void*(__thiscall*)(void* self, void* item, float* pos, float* rot);
    using StoreScenesFn = void(__thiscall*)(void* sceneInfo, uint32_t all);
    using CaptureFn = void(__thiscall*)(void* save, int slot);
    using SetModeFn = void(__thiscall*)(void* gameState, int mode);
    using ChangeAreaFn = void(__thiscall*)(void* area, const void* dti);
    using GameStateFlagFn = void(__thiscall*)(void* gameState, bool flag);
    using SetWeaponFn = void(__thiscall*)(void* unit, uint32_t item);
    constexpr uintptr_t kSetWeaponFn = 0x50D870;     // __thiscall(uPlayer*, item), ret 4
    constexpr size_t kUnitWeapon = 0x6950;           // u32 weapon id (0x4DD580 of the equipped item)
    using WeaponOfFn = int32_t(__thiscall*)(void* items, int32_t charId, int32_t item);
    constexpr uintptr_t kWeaponOf = 0x4DD580;        // __thiscall(sItem*, charId, item) -> weapon id or -1
    using SpawnUnitFn = void*(__thiscall*)(void* arrange, void* scene, uint32_t slot, uint32_t extra);
    constexpr uintptr_t kSpawnUnit = 0x410BB0;      // sArrange::spawnUnit(cScene*, slot, *0xDCF2E4), ret 0xC
    constexpr uintptr_t kSpawnExtra = 0xDCF2E4;     // its third argument (as 0x4109F0 passes it)
    constexpr uintptr_t kItemPutManager = 0xDCE0A8; // sItemPut*
    using StartGameOverFn = void(__thiscall*)(void* mgr, void* unit, int cause);
    using BitsFn = void(__thiscall*)(void* unit, uint32_t bits);
    constexpr size_t kUnitCollision = 0x16EC;         // u32: bit 0x1 not solid
    constexpr uint32_t kCollisionHeld = 0x300;        // +0x16EC 0x100 / 0x200: the damage and grab states
    constexpr size_t kUnitStatus = 0x68C4;            // u32 status (lock +0x67A0)
    constexpr uint32_t kStatusHeld = 0x1C0;           // what the damage states' release 0x516440 clears (puppet_held.h)
    constexpr uintptr_t kClearStatus = 0x512050;      // __thiscall(unit, bits), ret 4: +0x68C4 &= ~bits (locked)
    constexpr uintptr_t kSetSolid = 0x528EC0;         // __thiscall(unit, bits): +0x16EC &= ~bits

    // Shared death (M6 groundwork): combat_format.h GameOver 0x1D5 (reason PlayerDied, the
    // character), reliable. Sent when this PC's room phase becomes 14 (cRoomPhaseDead) by itself;
    // the other PC then starts its game over the way the player's death does.
    constexpr uintptr_t kRoomControl = 0xDCBEB4;      // sRoomControl*: +0xCC current phase
    constexpr int kPhaseDead = 14;
    constexpr uintptr_t kGameOverManager = 0xDCE11C;  // ecx of startGameOver (player think 0x5037C9)
    constexpr uintptr_t kStartGameOver = 0x5ADCA0;    // __thiscall(mgr, uPlayer*, cause), ret 8

    template <class T>
    T ReadAt(const void* base, size_t offset)
    {
        T v;
        std::memcpy(&v, static_cast<const uint8_t*>(base) + offset, sizeof(T));
        return v;
    }
    template <class T>
    void WriteAt(void* base, size_t offset, T v)
    {
        std::memcpy(static_cast<uint8_t*>(base) + offset, &v, sizeof(T));
    }
    template <class T>
    T* Global(uintptr_t address)
    {
        return *reinterpret_cast<T**>(address);
    }

    const enhanced::coop::GameOptions& Opt() { return enhanced::coop::GetConfig().game; }
    bool IsHost() { return enhanced::coop::GetConfig().role == net::Role::Host; }

    uint64_t NowMs64() { return GetTickCount64(); }

    enum class Area { Other, Title, InGameStart, Game };
    Area CurrentArea()
    {
        auto area = Global<uint8_t>(kArea);
        if (area == nullptr)
            return Area::Other;
        uint32_t count = ReadAt<uint32_t>(area, kAreaCount);
        if (count == 0 || count > 8)
            return Area::Other;
        for (int i = static_cast<int>(count) - 1; i >= 0; i--)
        {
            auto a = ReadAt<const uint8_t*>(area, kAreaArray + i * 4);
            if (a == nullptr)
                continue;
            switch (ReadAt<uintptr_t>(a, 0))
            {
            case kAreaVtTitle: return Area::Title;
            case kAreaVtInGameStart: return Area::InGameStart;
            case kAreaVtGame: return Area::Game;
            default: break;
            }
        }
        return Area::Other;
    }

    int RoomOfUnit(const uint8_t* unit)
    {
        auto scene = ReadAt<const uint8_t*>(unit, kUnitScene);
        return scene != nullptr ? ReadAt<int32_t>(scene, kSceneRoom) : -1;
    }

    // The loaded scene of `room` (in-use bit +0x04 set), or null.
    uint8_t* LoadedScene(int room)
    {
        auto si = Global<uint8_t>(kSceneInfo);
        if (si == nullptr)
            return nullptr;
        for (int i = 0; i < 4; i++)
        {
            auto scene = ReadAt<uint8_t*>(si, kSceneSlots + i * 4);
            if (scene != nullptr && (ReadAt<uint32_t>(scene, 4) & 1) != 0 && ReadAt<int32_t>(scene, kSceneRoom) == room)
                return scene;
        }
        return nullptr;
    }

    bool RoomLoaded(int room)
    {
        auto si = Global<uint8_t>(kSceneInfo);
        if (si == nullptr)
            return false;
        for (int i = 0; i < 4; i++)
        {
            auto scene = ReadAt<const uint8_t*>(si, kSceneSlots + i * 4);
            if (scene != nullptr && (ReadAt<uint32_t>(scene, 4) & 1) != 0 && ReadAt<int32_t>(scene, kSceneRoom) == room)
                return true;
        }
        return false;
    }

    // A loaded uItem of `room` whose node is `slot`.
    uint8_t* FindItemUnit(int room, int slot)
    {
        auto gc = Global<uint8_t>(kGameChara);
        if (gc == nullptr)
            return nullptr;
        for (int i = 0; i < 0x5A; i++)
        {
            auto unit = ReadAt<uint8_t*>(gc, 0x2C + i * 0x10);
            if (unit == nullptr || ReadAt<uintptr_t>(unit, 0) != kItemVtable)
                continue;
            if (ReadAt<int32_t>(unit, kUnitArrangeSlot) == slot && RoomOfUnit(unit) == room)
                return unit;
        }
        return nullptr;
    }

    // --- Session state ------------------------------------------------------------------------


    enum class Join
    {
        Idle,        // no session yet
        WaitSave,    // guest: waiting for the host's save record
        ToTitle,     // guest: going to the title screen to load the received record there
        Loading,     // guest: loading the received record
        Synced,      // the session runs
    };

    std::unique_ptr<sync::SyncSession> s_session;
    std::unique_ptr<sync::ArrangeView> s_view;
    uint32_t s_connection;
    Join s_join = Join::Idle;
    // Sync messages (all reliable) waiting for the session. Bounded: past the limit the ordered
    // stream would have a hole, so the connection is dropped and the reconnect resyncs.
    net::Inbox s_inbox;
    sync::SyncApply s_apply;
    sync::Outbox s_out;
    uint16_t s_lastRoom = sync::kNoRoom;
    bool s_applyingRemote;       // our own calls into hooked game code: not local events
    bool s_resyncWanted;         // guest: F5 "Co-op: resync"
    bool s_ownBagEdited;         // ApplyAll: the game edited our own bag (undo): diff before more messages
    bool s_dropTestWanted;       // F5 "Co-op: drop test"
    bool s_loadSawOtherArea;
    std::vector<uint8_t> s_pendingRecord; // guest: received record, applied at a safe point
    // Borrowed slot (guest load / host capture), restored afterwards.
    std::vector<uint8_t> s_slotBackup;
    int32_t s_slotBackupIndex = -1;
    int s_borrowedSlot = -1;  // the slot borrowed (the session's spare slot then: the config can change before the restore)
    bool s_slotBorrowed;
    bool s_guestLoadPending;     // LoadRecord ran; the borrowed slot goes back once the game area returns
    // Statistics.
    uint32_t s_roomDiffLogs;
    uint32_t s_flagOpsApplied, s_bagWrites, s_nodeOps, s_roomsApplied, s_snapshotsSent;
    uint32_t s_lastLogMs;
    char s_status[112] = "";
    bool s_remoteGameOver;       // the peer's player died: start our game over
    bool s_gameOverSent;         // our game over was sent (or came from the peer)
    bool s_playableFrame;        // SyncOnPlayable ran this frame (cleared by SyncOnLateFrame)
    // M14 (newgame_sync.h): the guest follows the host's New Game; the opening's skip vote.
    sync::NewGameFollow s_follow;
    sync::OpeningSkipVote s_openingVote;
    sync::OpeningSkipRetry s_openingRetry; // review O1: Esc again while the opening still plays here
    // M19 (caption_sync.h): the start caption together, Load Game in step.
    sync::CaptionSync s_caption;
    sync::LoadFollow s_loadFollow;
    bool s_captionSkipPending;   // the vote passed: close our caption once it shows
    std::vector<uint8_t> s_loadRecord; // host: the record its Load Game loads (sent once the guest follows)
    bool s_followInit;
    Area s_lastArea = Area::Other;
    bool s_recordAsked;          // guest: asked the host for its save record since the last reset
    uint64_t s_connectedAtMs;    // guest: when this connection was first seen idle (the ask waits 3 s)
    // Guest: the host's NewGame waits for an idle title menu (the attract demo's movie must end first:
    // starting the opening over it crashed in the movie player, 0xC443CA from 0x8AA129).
    struct PendingFollow
    {
        bool active = false;
        sync::NewGame m;
        uint64_t sinceMs = 0, lastEscMs = 0;
    };
    PendingFollow s_pendingFollow;
    // The title screen object (vtable 0xCE2A08): its update (+0x20, 0x5EBAD0) is hooked to know it.
    // +0x27C its state: below 7 the logos and the attract demo (3, 5), 7 "Start Game", 0x20 the main
    // menu, 0x22 the difficulty.
    constexpr uintptr_t kTitleUpdateSlot = 0xCE2A28, kTitleUpdate = 0x5EBAD0;
    constexpr int32_t kTitleStart = 7, kTitleMainMenu = 0x20;
    uint8_t* s_titleObject;

    sync::NewGameFollow& Follow()
    {
        if (!s_followInit)
        {
            sync::Player self = IsHost() ? sync::Player::Host : sync::Player::Guest;
            s_follow = sync::NewGameFollow(self);
            s_openingVote = sync::OpeningSkipVote(self);
            s_caption = sync::CaptionSync(self);
            s_loadFollow = sync::LoadFollow(self);
            s_captionSkipPending = false;
            s_followInit = true;
        }
        return s_follow;
    }

    // Enemy flags waiting for their resources (ApplyFlags).
    struct PendingSpawn
    {
        uint16_t id = 0;
        uint8_t value = 0;
        uint16_t room = 0;
        uint64_t startMs = 0;
    };
    std::vector<PendingSpawn> s_pendingSpawns;
    // 0x59C320 keeps one load state for every caller (sFlag +0x13C: 0 idle, 1 loading) and, once the
    // loads it asked for are done, sets the flag of whichever call comes next. So our spawn and a
    // script's SetEnemyFlag (op 0x27) must not overlap: ours waits while the state is the script's,
    // and the op yields while it is ours (Hook_SetEnemyFlagOp). M10 review.
    constexpr size_t kFlagLoadState = 0x13C;
    bool s_spawnOwnsLoad;

    int32_t FlagLoadState(const void* flags) { return *reinterpret_cast<const int32_t*>(static_cast<const uint8_t*>(flags) + kFlagLoadState); }

    // Drops the waiting spawns. A load we started is given up: its state goes back to idle, so a
    // later SetEnemyFlag asks for its own resources again instead of finishing ours.
    void ReleaseSpawnLoad()
    {
        if (s_spawnOwnsLoad)
        {
            if (auto flags = *reinterpret_cast<uint8_t**>(kFlagManager))
                *reinterpret_cast<int32_t*>(flags + kFlagLoadState) = 0;
            s_spawnOwnsLoad = false;
        }
    }

    void DropPendingSpawns()
    {
        s_pendingSpawns.clear();
        ReleaseSpawnLoad();
    }

    void ResetSession(const char* why)
    {
        if (s_session != nullptr || s_join != Join::Idle)
            enhanced::Log("coop: sync: session reset (%s)", why);
        s_session.reset();
        s_join = Join::Idle;
        s_inbox.Clear();
        s_apply.Clear();
        s_out.clear();
        s_lastRoom = sync::kNoRoom;
        s_resyncWanted = false;
        s_pendingRecord.clear();
        s_remoteGameOver = false;
        s_recordAsked = false;
        s_pendingFollow.active = false;
        DropPendingSpawns();
        enhanced::coop::EnemyReset(why);
    }

    sync::ArrangeView* View()
    {
        auto arrange = Global<uint8_t>(kArrange);
        if (arrange == nullptr)
            return nullptr;
        auto first = static_cast<uint16_t>(ReadAt<int32_t>(arrange, kArrangeLoctblCount));
        if (s_view == nullptr || s_view->NodePtr(0) != arrange + sync::kArrangeNodeBase || s_view->FirstDynamicSlot() != first)
            s_view = std::make_unique<sync::ArrangeView>(arrange, sync::kArrangeSize, first);
        return s_view.get();
    }

    // The game's free lists, linked through node +0x00. Slots below 1000 on +0x24FA4, others on +0x24FA8.
    sync::FreeList GameFreeList()
    {
        sync::FreeList f;
        f.take = [](uint16_t slot)
        {
            auto a = Global<uint8_t>(kArrange);
            size_t head = slot < 1000 ? kArrangeFreeLoc : kArrangeFreeFix;
            int32_t prev = -1, s = ReadAt<int32_t>(a, head);
            for (int guard = 0; s >= 0 && s < sync::kArrangeNodes && guard < sync::kArrangeNodes; guard++)
            {
                int32_t next = ReadAt<int32_t>(a, sync::kArrangeNodeBase + s * sync::kNodeSize);
                if (s == slot)
                {
                    if (prev < 0)
                        WriteAt<int32_t>(a, head, next);
                    else
                        WriteAt<int32_t>(a, sync::kArrangeNodeBase + prev * sync::kNodeSize, next);
                    return;
                }
                prev = s;
                s = next;
            }
            enhanced::Log("coop: sync: slot %u was not on its free list", slot);
        };
        f.release = [](uint16_t slot)
        {
            auto a = Global<uint8_t>(kArrange);
            size_t head = slot < 1000 ? kArrangeFreeLoc : kArrangeFreeFix;
            WriteAt<int32_t>(a, sync::kArrangeNodeBase + slot * sync::kNodeSize, ReadAt<int32_t>(a, head));
            WriteAt<int32_t>(a, head, slot);
        };
        return f;
    }

    bool ReadFrame(sync::GameFrame& g)
    {
        auto flags = Global<uint8_t>(kFlagManager);
        auto items = Global<uint8_t>(kItemManager);
        if (flags == nullptr || items == nullptr)
            return false;
        // While an enemy flag waits for its resources (PumpSpawns), the session's shadow already
        // holds the new value but the game doesn't yet: the frame shows the waiting value, or
        // OnLocalFrame would send the old one back to the other player as a local change (and
        // the new one again once the spawn completes, which can spawn the enemy twice there).
        static uint8_t s_frameFlags[sync::kFlagBytes];
        std::memcpy(s_frameFlags, flags + kFlagBits, sizeof(s_frameFlags));
        for (const auto& p : s_pendingSpawns)
            sync::SetBit(s_frameFlags, p.id, p.value != 0);
        g.flags = s_frameFlags;
        for (int c = 0; c < 2; c++)
            g.bags[c] = sync::BagData::From(items + kBagBase + c * 0x40, items[kBagByte + c]);
        // HP isn't compared: the puppet's HP is the remote HP shown with a delay, so it would
        // always differ for a moment. PlayerState carries HP.
        g.hp[0] = g.hp[1] = 0;
        return true;
    }

    uint16_t LocalRoom()
    {
        auto players = Global<uint8_t>(kPlayerManager);
        auto local = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
        int room = local != nullptr ? RoomOfUnit(local) : -1;
        return room >= 0 && room < sync::kRoomCount ? static_cast<uint16_t>(room) : sync::kNoRoom;
    }

    sync::SyncConfig MakeConfig()
    {
        sync::SyncConfig c;
        c.self = IsHost() ? sync::Player::Host : sync::Player::Guest;
        c.local = Opt().character == enhanced::coop::PlayerCharacter::Billy ? net::Character::Billy : net::Character::Rebecca;
        // Enemy flag n gates the records of a room whose flagA (record +0x0C) is n - 0x312.
        c.enemyFlagInRoom = [](uint16_t flag)
        {
            auto view = View();
            uint16_t room = LocalRoom();
            if (view == nullptr || room == sync::kNoRoom)
                return false;
            for (auto s : view->Slots(room))
                if (ReadAt<int32_t>(view->NodePtr(s), 0x08 + 0x0C) == flag - 0x312)
                    return true;
            return false;
        };
        return c;
    }

    void Send(sync::Outbox& out)
    {
        for (auto& m : out)
            if (!net::SendReliable(m.type, m.payload.data(), m.payload.size()))
                enhanced::Log("coop: sync: send 0x%03X (%zu bytes) failed", m.type, m.payload.size());
        out.clear();
    }

    // --- Save record capture / load (hard resync) -------------------------------------------------

    uint8_t* SaveObject()
    {
        auto mgr = Global<uint8_t>(kSaveManager);
        return mgr != nullptr ? ReadAt<uint8_t*>(mgr, kSaveManagerObj) : nullptr;
    }

    void BorrowSlot(uint8_t* save, int slot)
    {
        // Borrowed already (a second join record arrived before the first load finished): keep the
        // first backup, which holds the user's real slot.
        if (s_slotBorrowed)
        {
            enhanced::Log("coop: sync: save slot %d is still borrowed; keeping the first backup", slot + 1);
            return;
        }
        s_slotBackup.resize(2 * kRecordSize);
        std::memcpy(s_slotBackup.data(), save + kSaveRecords + slot * kRecordSize, kRecordSize);
        std::memcpy(s_slotBackup.data() + kRecordSize, save + kSaveMirror + slot * kRecordSize, kRecordSize);
        s_slotBackupIndex = ReadAt<int32_t>(Global<uint8_t>(kSaveManager), kSaveManagerSlot);
        s_borrowedSlot = slot;
        s_slotBorrowed = true;
    }

    void RestoreSlot()
    {
        if (!s_slotBorrowed)
            return;
        auto save = SaveObject();
        if (save == nullptr)
            return;
        int slot = s_borrowedSlot;
        std::memcpy(save + kSaveRecords + slot * kRecordSize, s_slotBackup.data(), kRecordSize);
        std::memcpy(save + kSaveMirror + slot * kRecordSize, s_slotBackup.data() + kRecordSize, kRecordSize);
        WriteAt<int32_t>(Global<uint8_t>(kSaveManager), kSaveManagerSlot, s_slotBackupIndex);
        s_slotBorrowed = false;
        enhanced::Log("coop: sync: borrowed save slot %d restored (current slot %d)", slot + 1, s_slotBackupIndex);
    }

    // The borrowed slot goes back as soon as the guest's load has left and re-entered the game area,
    // whatever happened to the connection or the session meanwhile (a reset must not leave the host's
    // record in the save mirror, which the next save writes). From SyncOnLateFrame in a session and
    // from SyncSlotTick every frame (review finding 2: a session that ended mid-load).
    void SlotTick(Area area)
    {
        if (s_guestLoadPending && area != Area::Game)
            s_loadSawOtherArea = true;
        if (sync::BorrowedSlotReturns(s_slotBorrowed, s_guestLoadPending, s_loadSawOtherArea, area == Area::Game))
        {
            RestoreSlot();
            if (!s_slotBorrowed)
                s_guestLoadPending = false;
        }
        else if (!s_slotBorrowed && s_guestLoadPending && area == Area::Game && s_loadSawOtherArea)
            s_guestLoadPending = false;
    }

    // The players' arrange nodes (wiki: Co-op, "Room state" and "Resync or join during a grab"). A
    // player's node is in the list of the room it was last moved into, and a record's room init
    // (0x60EC90) spawns only the lists of the two rooms 0x4124A0 stores in the capture: the rooms the
    // players' scenes are in (scene +8). The game moves a player's node when it changes rooms, but
    // the loader moves the puppet itself (Unpark, addChara), and a bot warp doesn't move it either:
    // the puppet's node stayed in the list of the room it was in before (tr21 after Join-Fast2 and a
    // warp into tr1e). A resync or mid-game join then loaded the host's record with no Billy (the
    // guest's controlled unit stayed Rebecca, partner NULL), and a zombie forced onto Billy read
    // NULL+0x44 (0x421D27). So before every capture each player's node goes into the list of the
    // room its unit is in. A unit the loader hides (parked or spectating) is left as it is.
    void FixPlayerNodes(const char* why)
    {
        auto players = Global<uint8_t>(kPlayerManager);
        auto view = View();
        if (players == nullptr || view == nullptr || !view->Valid())
            return;
        for (size_t at : {kPlayerControlled, kPlayerPartner})
        {
            auto unit = ReadAt<uint8_t*>(players, at);
            if (unit == nullptr || enhanced::coop::PlayerUnitParked(unit))
                continue;
            auto scene = ReadAt<const uint8_t*>(unit, kUnitScene);
            int32_t slot = ReadAt<int32_t>(unit, kUnitArrangeSlot);
            int32_t room = scene != nullptr ? ReadAt<int32_t>(scene, 8) : -1;
            if (slot < 0 || slot >= sync::kArrangeNodes || room < 0 || room >= sync::kRoomCount)
                continue;
            int32_t from = view->NodeRoom(static_cast<uint16_t>(slot));
            if (view->MoveToRoom(static_cast<uint16_t>(slot), static_cast<uint16_t>(room)))
            {
                auto vt = ReadAt<uintptr_t>(unit, 0);
                enhanced::Log("coop: sync: %s: %s's arrange node %d moved from room list %d to %d, the room it is in (%s)", why,
                             vt == kBillyVtMain || vt == kBillyVtDemo ? "Billy" : "Rebecca", slot, from, room,
                             at == kPlayerControlled ? "controlled" : "partner");
            }
        }
    }

    // Host: the game as a save record (0x6136D0 into the spare slot, which is put back at once).
    bool CaptureRecord(std::vector<uint8_t>& record)
    {
        auto save = SaveObject();
        if (save == nullptr || ReadAt<int32_t>(save, kSaveOp) != 0 || ReadAt<int32_t>(save, kSaveBusy) != 0)
            return false;
        // The puppet partner wears the remote player's weapon (M1 copies it with setWeapon), which
        // before the join comes from the guest's own save and needn't be in that character's bag
        // here. A record with such a partner crashed the guest's load at 0x5120B2 (room init ->
        // re-equip 0x4DB430 -> setWeapon). So the partner gets its bag's weapon for the capture.
        if (auto players = Global<uint8_t>(kPlayerManager))
            if (auto partner = ReadAt<uint8_t*>(players, kPlayerPartner))
                if (auto items = Global<uint8_t>(kItemManager))
                {
                    auto vt = ReadAt<uintptr_t>(partner, 0);
                    int c = vt == kBillyVtMain || vt == kBillyVtDemo ? 1 : 0;
                    const uint8_t* bag = items + kBagBase + c * 0x40;
                    int32_t equipped = ReadAt<int32_t>(bag, 0x3C);
                    int32_t weapon = 0;
                    if (equipped >= 0 && equipped < 6)
                        weapon = reinterpret_cast<WeaponOfFn>(kWeaponOf)(items, ReadAt<int32_t>(bag, 0),
                                                                         ReadAt<int32_t>(bag, 0x04 + equipped * 8));
                    if (weapon < 0)
                        weapon = 0;
                    uint32_t worn = ReadAt<uint32_t>(partner, kUnitWeapon);
                    if (worn != static_cast<uint32_t>(weapon))
                    {
                        reinterpret_cast<SetWeaponFn>(kSetWeaponFn)(partner, static_cast<uint32_t>(weapon));
                        enhanced::coop::PuppetWeaponReset();
                        enhanced::Log("coop: sync: capture: partner weapon %u -> %d (its bag's) for the record", worn, weapon);
                    }
                }
        // The puppet is not solid while the network drives it (+0x16EC bit 0x1, which the player's
        // record keeps): clear it for the capture; the next driven frame sets it again.
        if (auto players = Global<uint8_t>(kPlayerManager))
            if (auto partner = ReadAt<uint8_t*>(players, kPlayerPartner))
            {
                if (ReadAt<uint32_t>(partner, kUnitCollision) & 1)
                {
                    reinterpret_cast<BitsFn>(kSetSolid)(partner, 1);
                    enhanced::Log("coop: sync: capture: puppet made solid again for the record");
                }
                // The damage and grab bits 0x100 / 0x200 and the status 0x100 go into the record too (record
                // +0x10 0x100 / 0x800 / 0x200, 0x512EC0): the puppet's come from the remote player's state
                // (puppet_held.h), not from a damage state of its own, and would load as a character no
                // zombie attacks. The next driven frame sets the bits again if the remote player is held.
                if (enhanced::coop::PuppetDriven())
                {
                    uint32_t bits = ReadAt<uint32_t>(partner, kUnitCollision) & kCollisionHeld;
                    uint32_t status = ReadAt<uint32_t>(partner, kUnitStatus) & kStatusHeld;
                    if (bits != 0)
                        reinterpret_cast<BitsFn>(kSetSolid)(partner, kCollisionHeld);
                    if (status != 0)
                        reinterpret_cast<BitsFn>(kClearStatus)(partner, kStatusHeld);
                    if (bits != 0 || status != 0)
                        enhanced::Log("coop: sync: capture: the puppet's damage bits 0x%X and status 0x%X cleared for the record", bits,
                                     status);
                }
            }
        int slot = Opt().spareSlot;
        // cSaveManager outside the 20 records and the 20 mirrors (header, the gap between them, the
        // tail): a capture into the borrowed slot must leave it as it was. Checked on every capture.
        struct Range
        {
            size_t at, size;
        };
        constexpr Range kOutside[] = {{0x00, kSaveRecords}, {kSaveRecords + 20 * kRecordSize, kSaveMirror - (kSaveRecords + 20 * kRecordSize)},
                                      {kSaveMirror + 20 * kRecordSize, 0xB8}};
        std::vector<uint8_t> before;
        for (const auto& r : kOutside)
            before.insert(before.end(), save + r.at, save + r.at + r.size);
        FixPlayerNodes("capture");
        BorrowSlot(save, slot);
        s_applyingRemote = true;
        reinterpret_cast<CaptureFn>(kCapture)(save, slot);
        s_applyingRemote = false;
        record.assign(save + kSaveMirror + slot * kRecordSize, save + kSaveMirror + (slot + 1) * kRecordSize);
        RestoreSlot();
        {
            char diffs[160] = "";
            size_t n = 0, k = 0;
            int count = 0;
            for (const auto& r : kOutside)
                for (size_t i = 0; i < r.size; i++, k++)
                    if (save[r.at + i] != before[k])
                    {
                        if (count++ < 8 && n + 24 < sizeof(diffs))
                            n += std::snprintf(diffs + n, sizeof(diffs) - n, " +0x%X:%02X>%02X", static_cast<unsigned>(r.at + i), before[k],
                                               save[r.at + i]);
                    }
            enhanced::Log("coop: sync: capture: %d byte(s) of cSaveManager outside the records changed%s", count, diffs);
        }
        return true;
    }

    // Guest: loads a record the way the title screen does (aInGameStart mode 1 -> applySlot).
    bool LoadRecord(const std::vector<uint8_t>& record)
    {
        auto save = SaveObject();
        auto gameState = Global<void>(kGameState);
        auto area = Global<void>(kArea);
        if (save == nullptr || gameState == nullptr || area == nullptr || record.size() != kRecordSize ||
            ReadAt<int32_t>(save, kSaveOp) != 0 || ReadAt<int32_t>(save, kSaveBusy) != 0)
            return false;
        int slot = Opt().spareSlot;
        BorrowSlot(save, slot);
        std::memcpy(save + kSaveMirror + slot * kRecordSize, record.data(), kRecordSize);
        WriteAt<int32_t>(Global<uint8_t>(kSaveManager), kSaveManagerSlot, slot);
        // As the title's Load Game: its load op applies the slot right after the disk read
        // (0x6127D0); then 0x5ECAFA restores the +0x60 flag and starts mode 1 (0x405460 applies
        // the slot sSaveManager+0x24 again and starts its room).
        s_guestLoadPending = true;
        s_loadSawOtherArea = false;
        reinterpret_cast<CaptureFn>(kApplyRecord)(save, slot);
        reinterpret_cast<GameStateFlagFn>(kGameStateRestore)(gameState, record[8] != 0);
        reinterpret_cast<SetModeFn>(kGameStateSetMode)(gameState, 1);
        auto vtable = *reinterpret_cast<void* const* const*>(area);
        reinterpret_cast<ChangeAreaFn>(vtable[kAreaChangeAreaSlot])(area, reinterpret_cast<const void*>(kAreaGameStartDti));
        return true;
    }

    // Guest: the host's New Game, started the way the title's New Game does (0x5ED170 after the Game
    // Setup screen): the difficulty (title state 0x22 writes sGameState +0x34), 0x59D530(false),
    // setMode(0), changeArea(aInGameStart). aInGameStart's mode 0 (0x4057A0) then sets up the new game
    // and the opening plays.
    bool StartFollowedNewGame(uint8_t difficulty)
    {
        auto gameState = Global<uint8_t>(kGameState);
        auto area = Global<void>(kArea);
        if (gameState == nullptr || area == nullptr)
            return false;
        WriteAt<int32_t>(gameState, kGameStateDifficulty, difficulty);
        reinterpret_cast<GameStateFlagFn>(kGameStateRestore)(gameState, false);
        reinterpret_cast<SetModeFn>(kGameStateSetMode)(gameState, 0);
        auto vtable = *reinterpret_cast<void* const* const*>(area);
        reinterpret_cast<ChangeAreaFn>(vtable[kAreaChangeAreaSlot])(area, reinterpret_cast<const void*>(kAreaGameStartDti));
        return true;
    }

    // --- Apply ----------------------------------------------------------------------------------

    // An enemy flag set in this room spawns its records the way the script's SetEnemyFlag (op
    // 0x27, 0x577970) does: through 0x59C320, which first loads the chara resources the records
    // need (0x59C680 asks; sFlag +0x13C is its state) and returns 1 only once it has set the flag
    // and spawned them, so it runs again on later frames. setFlag (0x59BD50) spawns at once: sh1d
    // T15 sets enemy flag 111 right after Demo 51, and the guest's Centurion came without its
    // model or motions (motion 0xFFFF, child scene null) and stayed invisible.
    bool IsEnemyFlag(uint16_t id) { return id >= 0x312 && id < 0x412; }

    void PumpSpawns()
    {
        auto flags = Global<void>(kFlagManager);
        if (flags == nullptr)
            return;
        if (s_pendingSpawns.empty())
        {
            ReleaseSpawnLoad(); // the spawn that owned it was dropped
            return;
        }
        auto& p = s_pendingSpawns.front();
        uint64_t now = NowMs64();
        if (LocalRoom() != p.room || now - p.startMs > 30000)
        {
            ReleaseSpawnLoad();
            reinterpret_cast<SetFlagFn>(kSetFlagRaw)(flags, p.id, p.value);
            enhanced::Log("coop: sync: enemy flag 0x%03X=%u: %s; set raw", p.id, p.value,
                         LocalRoom() != p.room ? "this player left the room before its resources loaded" : "its resources didn't load in 30 s");
            s_pendingSpawns.erase(s_pendingSpawns.begin());
            return;
        }
        if (!s_spawnOwnsLoad && FlagLoadState(flags) != 0)
            return; // a script's SetEnemyFlag is loading: ours goes after it
        bool done = (reinterpret_cast<SetEnemyFlagFn>(kSetEnemyFlag)(flags, p.id, p.value) & 0xFF) != 0;
        s_spawnOwnsLoad = !done && FlagLoadState(flags) != 0;
        if (done)
        {
            enhanced::Log("coop: sync: enemy flag 0x%03X=%u set after loading its resources (%llu ms)", p.id, p.value,
                         static_cast<unsigned long long>(now - p.startMs));
            s_pendingSpawns.erase(s_pendingSpawns.begin());
        }
    }

    void ApplyFlags(const sync::FlagApply& f)
    {
        auto flags = Global<void>(kFlagManager);
        if (flags == nullptr)
            return;
        for (const auto& op : f.ops)
        {
            // A later value of a flag whose spawn waits replaces it; if that spawn owned the load,
            // the load is given up (or the next spawn, or the script's op, would wait on it forever).
            if (!s_pendingSpawns.empty() && s_pendingSpawns.front().id == op.id)
                ReleaseSpawnLoad();
            std::erase_if(s_pendingSpawns, [&](const PendingSpawn& p) { return p.id == op.id; });
            if (op.method == sync::FlagApplyMethod::Raw)
                reinterpret_cast<SetFlagFn>(kSetFlagRaw)(flags, op.id, op.value);
            else if (IsEnemyFlag(op.id) && op.value != 0)
            {
                bool idle = s_pendingSpawns.empty() && FlagLoadState(flags) == 0;
                bool done = idle && (reinterpret_cast<SetEnemyFlagFn>(kSetEnemyFlag)(flags, op.id, op.value) & 0xFF) != 0;
                if (idle)
                    s_spawnOwnsLoad = !done && FlagLoadState(flags) != 0;
                if (!done)
                {
                    s_pendingSpawns.push_back({op.id, op.value, LocalRoom(), NowMs64()});
                    enhanced::Log("coop: sync: enemy flag 0x%03X=%u waits for its resources to load", op.id, op.value);
                }
            }
            else
                reinterpret_cast<SetFlagFn>(kSetFlag)(flags, op.id, op.value);
            s_flagOpsApplied++;
        }
        if (!f.ops.empty())
        {
            char list[160];
            size_t n = 0;
            list[0] = '\0';
            for (size_t i = 0; i < f.ops.size() && n + 16 < sizeof(list); i++)
                n += std::snprintf(list + n, sizeof(list) - n, "%s0x%03X=%u%s", i ? " " : "", f.ops[i].id, f.ops[i].value,
                                   f.ops[i].method == sync::FlagApplyMethod::Raw ? "(raw)" : "");
            enhanced::Log("coop: sync: applied %zu remote flag(s): %s%s", f.ops.size(), list, f.bgmRefresh ? " + BGM refresh" : "");
        }
        if (f.bgmRefresh)
            if (auto bgm = Global<void>(kBgmManager))
                reinterpret_cast<ThisFn>(kBgmRefresh)(bgm);
    }

    void LogBag(const char* what, uint8_t c, const sync::BagData& b)
    {
        char list[128];
        size_t n = 0;
        list[0] = '\0';
        for (int s = 0; s < 7; s++)
            n += std::snprintf(list + n, sizeof(list) - n, "%s%d:%dx%d", s ? " " : "", s + 1, static_cast<int>(b.Word(1 + s * 2)),
                               static_cast<int>(b.Word(2 + s * 2)));
        enhanced::Log("coop: sync: %s %s's bag: %s equipped %d", what, c == 0 ? "Rebecca" : "Billy", list,
                     static_cast<int>(b.Word(15)));
    }

    void ApplyBag(const sync::BagWrite& w)
    {
        auto items = Global<uint8_t>(kItemManager);
        if (items == nullptr || w.character > 1)
            return;
        std::memcpy(items + kBagBase + w.character * 0x40, w.bag.bytes.data(), 0x40);
        items[kBagByte + w.character] = static_cast<uint8_t>(w.bag.Word(16));
        s_bagWrites++;
        LogBag("wrote", w.character, w.bag);
    }

    // Our half of a rejected bag action (the owner refused the other half and no retry fits):
    // with the game's removeItem/addItem on our own bag, so the next diff sends it (our bag: an
    // owner change, not an echo). What doesn't fit goes on the floor at our feet through the
    // inventory's drop (sItemPut::put via Hook_ItemPut, so the peer gets the drop too).
    void UndoBag(const sync::BagUndo& u)
    {
        auto items = Global<uint8_t>(kItemManager);
        if (items == nullptr || u.character > 1)
            return;
        const char* who = u.character == 0 ? "Rebecca" : "Billy";
        void* bag = items + kBagBase + u.character * 0x40;
        for (const auto& it : u.remove)
        {
            int r = reinterpret_cast<BagRemoveFn>(kBagRemoveItem)(bag, it.id, it.count);
            enhanced::Log("coop: sync: bag proposal %u undone: item %d x%d taken back out of %s's bag (slot %d)", u.proposal,
                         it.id, it.count, who, r);
        }
        for (const auto& it : u.add)
        {
            int r = reinterpret_cast<BagAddFn>(kBagAddItem)(bag, it.id, it.count);
            if (r >= 0)
            {
                enhanced::Log("coop: sync: bag proposal %u undone: item %d x%d put back into %s's bag (slot %d)", u.proposal,
                             it.id, it.count, who, r);
                continue;
            }
            auto players = Global<uint8_t>(kPlayerManager);
            auto local = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
            auto put = Global<void>(kItemPutManager);
            if (local == nullptr || put == nullptr)
            {
                enhanced::Log("coop: sync: bag proposal %u undone: %s's bag is full and there is no player to drop "
                             "item %d x%d at: ITEM LOST", u.proposal, who, it.id, it.count);
                continue;
            }
            int32_t item[2] = {it.id, it.count};
            float pos[3] = {ReadAt<float>(local, 0x40), ReadAt<float>(local, 0x44), ReadAt<float>(local, 0x48)};
            float rot[3] = {0, 0, 0};
            void* unit = enhanced::coop::Hook_ItemPut(put, nullptr, item, pos, rot);
            enhanced::Log("coop: sync: bag proposal %u undone: %s's bag is full: item %d x%d dropped at %.0f %.0f %.0f%s",
                         u.proposal, who, it.id, it.count, pos[0], pos[1], pos[2], unit != nullptr ? "" : " (put FAILED: item lost)");
        }
    }

    // In a loaded room a node written from the peer gets its unit now, the way room entry does (0x4109F0).
    void* SpawnIfLoaded(uint16_t room, uint16_t slot)
    {
        auto scene = LoadedScene(room);
        if (scene == nullptr || FindItemUnit(room, slot) != nullptr)
            return nullptr;
        s_applyingRemote = true;
        auto unit = static_cast<uint8_t*>(reinterpret_cast<SpawnUnitFn>(kSpawnUnit)(
            Global<void>(kArrange), scene, slot, *reinterpret_cast<uint32_t*>(kSpawnExtra)));
        s_applyingRemote = false;
        // Records are scene-relative (saveRoomOnExit subtracts scene +0x20); the unit is in world space.
        if (unit != nullptr)
            for (int i = 0; i < 3; i++)
                WriteAt<float>(unit, 0x40 + i * 4, ReadAt<float>(unit, 0x40 + i * 4) + ReadAt<float>(scene, 0x20 + i * 4));
        return unit;
    }

    void ApplyNode(const sync::NodeOp& op, sync::Outbox& out)
    {
        auto view = View();
        if (view == nullptr)
            return;
        auto free = GameFreeList();
        char code[16];
        enhanced::FormatRoomCode(op.room, code);
        s_nodeOps++;
        switch (op.kind)
        {
        case sync::NodeOpKind::RemovePickup:
            if (auto unit = FindItemUnit(op.room, op.slot))
            {
                s_applyingRemote = true;
                reinterpret_cast<PickupFn>(kItemPickup)(nullptr, unit);
                s_applyingRemote = false;
                enhanced::Log("coop: sync: remote pickup %s slot %u (item %d x%d): item taken off the floor here", code, op.slot,
                             op.item, op.amount);
            }
            else
            {
                view->RemovePickup(op.room, op.slot, free);
                enhanced::Log("coop: sync: remote pickup %s slot %u (item %d x%d): node updated", code, op.slot, op.item, op.amount);
            }
            break;
        case sync::NodeOpKind::WriteNode:
        {
            view->WriteNode(op.room, op.slot, op.node, free);
            void* unit = SpawnIfLoaded(op.room, op.slot);
            enhanced::Log("coop: sync: node %s slot %u written (item %d x%d)%s", code, op.slot, op.item, op.amount,
                         unit != nullptr ? ", unit spawned in the loaded room" : "");
            break;
        }
        case sync::NodeOpKind::FreeNode:
            if (auto unit = FindItemUnit(op.room, op.slot))
            {
                s_applyingRemote = true;
                reinterpret_cast<PickupFn>(kItemPickup)(nullptr, unit);
                s_applyingRemote = false;
            }
            else
                view->FreeNode(op.room, op.slot, free);
            enhanced::Log("coop: sync: node %s slot %u freed", code, op.slot);
            break;
        case sync::NodeOpKind::AllocateForPeer:
        {
            int slot = reinterpret_cast<AllocFn>(kArrangeAlloc)(Global<void>(kArrange), op.room);
            if (slot < 0)
            {
                enhanced::Log("coop: sync: no free node for the peer's drop in %s", code);
                break;
            }
            view->WriteNode(op.room, static_cast<uint16_t>(slot), op.node, free);
            SpawnIfLoaded(op.room, static_cast<uint16_t>(slot));
            s_session->LocalEvent(out, [&](sync::RoomSync& r, sync::Outbox& o)
                                  { r.ConfirmPeerDrop(op.room, static_cast<uint16_t>(slot), op.fromSlot, op.node, o); });
            enhanced::Log("coop: sync: peer drop in %s: slot %u (peer's %u)", code, slot, op.fromSlot);
            break;
        }
        case sync::NodeOpKind::MoveNode:
            view->WriteNode(op.room, op.slot, op.node, free);
            if (op.freeFrom)
                view->FreeNode(op.room, op.fromSlot, free);
            if (auto unit = FindItemUnit(op.room, op.fromSlot))
                WriteAt<int32_t>(unit, kUnitArrangeSlot, op.slot);
            enhanced::Log("coop: sync: our drop in %s moved from slot %u to %u", code, op.fromSlot, op.slot);
            break;
        case sync::NodeOpKind::UndoPickup:
        {
            auto items = Global<uint8_t>(kItemManager);
            uint8_t c = Opt().character == enhanced::coop::PlayerCharacter::Billy ? 1 : 0;
            if (items != nullptr)
            {
                s_applyingRemote = true;
                int r = reinterpret_cast<BagRemoveFn>(kBagRemoveItem)(items + kBagBase + c * 0x40, op.item, op.amount);
                s_applyingRemote = false;
                s_ownBagEdited = true;
                enhanced::Log("coop: sync: pickup of item %d x%d in %s refused by the owner: removed from the bag (%d)", op.item,
                             op.amount, code, r);
            }
            break;
        }
        }
    }

    void ApplyRoomNodes(const sync::RoomNodes& r)
    {
        auto view = View();
        if (view == nullptr)
            return;
        char code[16];
        enhanced::FormatRoomCode(r.room, code);
        if (RoomLoaded(r.room))
        {
            // Live units are newer than the nodes here; only take picked-up items off the floor.
            int removed = 0;
            for (const auto& e : r.nodes)
                if (e.slot < view->FirstDynamicSlot() && sync::LoadI32(e.node.bytes.data() + sync::kNodeRecordType) == 0)
                    if (auto unit = FindItemUnit(r.room, e.slot))
                    {
                        s_applyingRemote = true;
                        reinterpret_cast<PickupFn>(kItemPickup)(nullptr, unit);
                        s_applyingRemote = false;
                        removed++;
                    }
            enhanced::Log("coop: sync: room %s (%zu nodes, reason %u) is loaded here: %d picked-up item(s) removed, rest skipped",
                         code, r.nodes.size(), static_cast<unsigned>(r.reason), removed);
            return;
        }
        if (r.reason == sync::RoomNodesReason::Resync && s_roomDiffLogs < 4)
        {
            // Which node bytes differed (diagnostics for the hash mismatches right after a join).
            s_roomDiffLogs++;
            char list[200];
            size_t n = 0;
            list[0] = '\0';
            for (const auto& e : r.nodes)
            {
                const uint8_t* local = view->NodePtr(e.slot);
                for (size_t o = 0; o < sync::kNodeSize && n + 24 < sizeof(list); o++)
                    if (o >= 4 && local[o] != e.node.bytes[o])
                    {
                        n += std::snprintf(list + n, sizeof(list) - n, " %u+%02zX:%02X>%02X", e.slot, o, local[o], e.node.bytes[o]);
                        break;
                    }
            }
            enhanced::Log("coop: sync: room %s resync: %zu nodes here, %zu from the peer; first differing byte per node:%s",
                         code, view->Slots(r.room).size(), r.nodes.size(), list);
        }
        view->ApplyRoom(r, GameFreeList());
        s_roomsApplied++;
        enhanced::Log("coop: sync: room %s applied (%zu nodes, reason %u)", code, r.nodes.size(), static_cast<unsigned>(r.reason));
    }

    // Stores the live units of every loaded scene into sArrange (what a save does first).
    void StoreLiveRooms()
    {
        if (auto si = Global<void>(kSceneInfo))
            reinterpret_cast<StoreScenesFn>(kStoreScenes)(si, 1);
    }

    void SendSnapshotsFor(const std::vector<sync::Handoff>& handoffs, sync::Outbox& out)
    {
        bool stored = false;
        for (const auto& h : handoffs)
        {
            char code[16];
            enhanced::FormatRoomCode(h.room, code);
            enhanced::Log("coop: sync: room %s owner %s -> %s%s", code, h.from == sync::Player::Host ? "host" : "guest",
                         h.to == sync::Player::Host ? "host" : "guest", h.snapshot && h.from == s_session->Self() ? ": sending it" : "");
            if (!h.snapshot || h.from != s_session->Self())
                continue;
            if (!stored && RoomLoaded(h.room))
            {
                StoreLiveRooms();
                stored = true;
            }
            s_session->SendRoomSnapshot(h.room, out);
            s_snapshotsSent++;
        }
    }

    // Applies s_apply. Returns false when a save record must be loaded first.
    void ApplyAll(sync::Outbox& out)
    {
        ApplyFlags(s_apply.flags);
        for (const auto& b : s_apply.bags)
            ApplyBag(b);
        for (const auto& r : s_apply.rooms)
            ApplyRoomNodes(r);
        for (const auto& n : s_apply.nodes)
            ApplyNode(n, out);
        if (!s_apply.handoffs.empty())
            SendSnapshotsFor(s_apply.handoffs, out);
        for (const auto& rp : s_apply.rejectedProposals)
        {
            char what[48];
            if (rp.outcome == sync::BagOutcome::Retried)
                std::snprintf(what, sizeof(what), "retried as proposal %u", rp.retry);
            else
                std::snprintf(what, sizeof(what), "%s", rp.outcome == sync::BagOutcome::Undone ? "our half undone" : "nothing of ours to undo");
            enhanced::Log("coop: sync: our change to %s's bag (proposal %u, attempt %u) was rejected by its owner: %s",
                         rp.proposal.character == 0 ? "Rebecca" : "Billy", rp.proposal.id, rp.attempts + 1u, what);
        }
        for (const auto& u : s_apply.bagUndos)
            UndoBag(u);
        if (!s_apply.bagUndos.empty())
            s_ownBagEdited = true;
        if (s_apply.saveRequested && IsHost())
        {
            std::vector<uint8_t> record;
            if (CaptureRecord(record))
            {
                // #176: the guest loads this record from its title: both games freeze until it has.
                // JoinHold goes out now, ahead of the record (queued in `out`, sent after this).
                enhanced::coop::JoinHostBegin();
                s_session->SendSave(record.data(), record.size(), out);
                enhanced::Log("coop: sync: save record captured and sent (%zu bytes) for a hard resync", record.size());
            }
        }
        if (s_apply.saveRecord)
            s_pendingRecord = std::move(*s_apply.saveRecord);
        s_apply.Clear();
    }

    // Feeds queued messages to the session, stopping after a save record (the rest waits for the load).
    void ProcessInbox(uint64_t now)
    {
        net::Message m;
        while (s_inbox.Pop(1, m))
        {
            if (!s_session->OnMessage(m.type, m.payload, now, s_apply, s_out))
                enhanced::Log("coop: sync: message 0x%03X (%zu bytes) malformed", m.type, m.payload.size());
            bool record = s_apply.saveRecord.has_value();
            s_ownBagEdited = false;
            ApplyAll(s_out);
            // The game just edited our own bag (undo): the shadow is behind it, so the rest waits
            // for the next diff (an accepted proposal writes our bag whole from the shadow).
            if (record || s_ownBagEdited)
                break;
        }
    }

    // #176: a guest that joins while its title still plays the logos or the attract demo (title states
    // below 6) loads once the title screen shows: Esc ends the movie first. A new game started over the
    // attract movie crashed in the movie player (M14), and a load changes the area the same way.
    uint64_t s_loadEscMs;
    bool s_loadWaitLogged;
    bool TitleReadyForLoad()
    {
        if (s_titleObject == nullptr || CurrentArea() != Area::Title)
            return true;
        int32_t state = ReadAt<int32_t>(s_titleObject, 0x27C);
        if (state >= 6)
        {
            s_loadWaitLogged = false;
            return true;
        }
        uint64_t now = NowMs64();
        if (!s_loadWaitLogged)
            enhanced::Log("coop: sync: the host's save record waits for the title screen (title state 0x%X: a movie plays): Esc", state);
        s_loadWaitLogged = true;
        if (now - s_loadEscMs > 800)
        {
            s_loadEscMs = now;
            enhanced::coop::StoryPressEsc("the host's save record waits for the title screen");
        }
        return false;
    }

    void StartGuestLoad(const char* why)
    {
        DropPendingSpawns();
        // A load from the game itself hits a fatalAssert in the room init (tsl/array.h:50 from
        // 0x618C94, a camera cut >= 20), so the game goes to the title screen first; the load runs
        // from there like the title's Load Game (SyncOnLateFrame).
        if (CurrentArea() == Area::Game)
        {
            auto area = Global<void>(kArea);
            if (area == nullptr)
                return;
            enhanced::Log("coop: sync: going to the title screen to load the host's save record: %s", why);
            auto vtable = *reinterpret_cast<void* const* const*>(area);
            reinterpret_cast<ChangeAreaFn>(vtable[kAreaChangeAreaSlot])(area, reinterpret_cast<const void*>(kAreaTitleDti));
            s_join = Join::ToTitle;
            return;
        }
        if (!TitleReadyForLoad())
            return;
        enhanced::Log("coop: sync: loading the host's save record (%zu bytes): %s", s_pendingRecord.size(), why);
        if (LoadRecord(s_pendingRecord))
        {
            s_join = Join::Loading;
            s_loadSawOtherArea = false;
        }
        else
            enhanced::Log("coop: sync: the save manager is busy; retrying");
        if (s_join == Join::Loading)
            s_pendingRecord.clear();
    }

    // Guest before the load: feeds the inbox to the session until the host's save record (the
    // rest waits); everything before it is about a game we are about to replace.
    bool ReceiveRecord(uint64_t now)
    {
        net::Message m;
        while (s_pendingRecord.empty() && s_inbox.Pop(1, m))
        {
            s_session->OnMessage(m.type, m.payload, now, s_apply, s_out);
            if (s_apply.saveRecord)
                s_pendingRecord = std::move(*s_apply.saveRecord);
            s_apply.Clear();
        }
        Send(s_out);
        return !s_pendingRecord.empty();
    }

    void StartSession(const sync::GameFrame& g, const char* why)
    {
        DropPendingSpawns();
        if (s_session == nullptr)
            s_session = std::make_unique<sync::SyncSession>(MakeConfig());
        s_session->SetArrange(View());
        s_session->Start(g, s_out);
        s_join = Join::Synced;
        s_lastRoom = sync::kNoRoom;
        LogBag("start: own", Opt().character == enhanced::coop::PlayerCharacter::Billy ? 1 : 0,
               g.bags[Opt().character == enhanced::coop::PlayerCharacter::Billy ? 1 : 0]);
        enhanced::Log("coop: sync: session started as %s (%s); flags hash %016llX", IsHost() ? "host" : "guest", why,
                     static_cast<unsigned long long>(sync::HashFlags(g.flags)));
    }

    uint32_t s_seenMismatches;
    uint64_t s_lastMismatchMs;

    void UpdateStatusText()
    {
        if (!Opt().sync)
        {
            s_status[0] = '\0';
            return;
        }
        if (s_followInit && s_caption.OwnsEsc())
        {
            bool me = s_caption.Voted(IsHost() ? sync::Player::Host : sync::Player::Guest);
            bool peer = s_caption.Voted(IsHost() ? sync::Player::Guest : sync::Player::Host);
            if (s_caption.Holding())
                std::snprintf(s_status, sizeof(s_status), "waiting for the other player's game");
            else
                std::snprintf(s_status, sizeof(s_status), "start text together%s", me ? ", skip voted" : peer ? ", Esc: skip too" : ", Esc: skip vote");
            return;
        }
        switch (s_join)
        {
        case Join::Idle:
        case Join::WaitSave:
            if (s_followInit && Follow().InOpening())
            {
                bool me = s_openingVote.Voted(IsHost() ? sync::Player::Host : sync::Player::Guest);
                bool peer = s_openingVote.Voted(IsHost() ? sync::Player::Guest : sync::Player::Host);
                std::snprintf(s_status, sizeof(s_status), "opening together%s", me ? ", skip voted" : peer ? ", Esc: skip too" : ", Esc: skip vote");
            }
            else if (s_join == Join::Idle)
                std::snprintf(s_status, sizeof(s_status), "sync idle");
            else
                std::snprintf(s_status, sizeof(s_status), "waiting for host game");
            break;
        case Join::ToTitle:
        case Join::Loading: std::snprintf(s_status, sizeof(s_status), "loading host game"); break;
        case Join::Synced:
        {
            const auto& d = s_session->Desync().Stats();
            uint64_t now = NowMs64();
            if (d.mismatches != s_seenMismatches)
            {
                s_seenMismatches = d.mismatches;
                s_lastMismatchMs = now;
            }
            bool recent = s_lastMismatchMs != 0 && now - s_lastMismatchMs < 4500;
            if (recent)
                std::snprintf(s_status, sizeof(s_status), "desync %u", d.resyncs);
            else if (d.resyncs != 0)
                std::snprintf(s_status, sizeof(s_status), "sync ok (%u fixed)", d.resyncs);
            else
                std::snprintf(s_status, sizeof(s_status), "sync ok");
            const char* e = enhanced::coop::EnemyStatus();
            if (e[0] != '\0')
            {
                size_t n = std::strlen(s_status);
                std::snprintf(s_status + n, sizeof(s_status) - n, " | %s", e);
            }
            break;
        }
        }
    }
}

namespace enhanced::coop
{
    // Pickup / drop call sites: local node events.
    void __fastcall Hook_ItemPickup(void* self, void* /*edx*/, uint8_t* unit)
    {
        int room = -1, slot = -1, item = 0, amount = 0;
        bool active = !s_applyingRemote && s_session != nullptr && s_join == Join::Synced && unit != nullptr;
        if (active)
            Guarded([&]
            {
                room = RoomOfUnit(unit);
                slot = ReadAt<int32_t>(unit, kUnitArrangeSlot);
                if (auto put = ReadAt<const uint8_t*>(unit, 0x67A0)) // sItemPut slot: +4 id, +8 amount
                {
                    item = ReadAt<int32_t>(put, 4);
                    amount = ReadAt<int32_t>(put, 8);
                }
            });
        reinterpret_cast<PickupFn>(kItemPickup)(self, unit);
        if (!active || room < 0 || room >= sync::kRoomCount || slot < 0)
            return;
        char code[16];
        FormatRoomCode(room, code);
        Log("coop: sync: local pickup %s slot %d (item %d x%d)", code, slot, item, amount);
        s_session->LocalEvent(s_out, [&](sync::RoomSync& r, sync::Outbox& o)
                              { r.OnLocalPickup(static_cast<uint16_t>(room), static_cast<uint16_t>(slot), item, amount, o); });
        Send(s_out);
    }

    void* __fastcall Hook_ItemPut(void* self, void* /*edx*/, int32_t* item, float* pos, float* rot)
    {
        auto unit = static_cast<uint8_t*>(reinterpret_cast<PutFn>(kItemPut)(self, item, pos, rot));
        if (s_applyingRemote || s_session == nullptr || s_join != Join::Synced || unit == nullptr)
            return unit;
        Guarded([&]
        {
            int room = RoomOfUnit(unit);
            int slot = ReadAt<int32_t>(unit, kUnitArrangeSlot);
            auto view = View();
            if (view == nullptr || room < 0 || room >= sync::kRoomCount || slot < 0 || slot >= sync::kArrangeNodes)
                return;
            sync::Node node;
            std::memcpy(node.bytes.data(), view->NodePtr(static_cast<uint16_t>(slot)), sync::kNodeSize);
            char code[16];
            FormatRoomCode(room, code);
            Log("coop: sync: local drop %s slot %d (item %d x%d)", code, slot, item[0], item[1]);
            s_session->LocalEvent(s_out, [&](sync::RoomSync& r, sync::Outbox& o)
                                  { r.OnLocalDrop(static_cast<uint16_t>(room), static_cast<uint16_t>(slot), node, item[0], item[1], o); });
            Send(s_out);
        });
        return unit;
    }

    // A `call rel32` (0xE8), or with `opcode` 0xE9 a tail `jmp rel32`, to `expected` now goes to `hook`.
    bool PatchCall(uintptr_t site, uintptr_t expected, void* hook, uint8_t opcode = 0xE8)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        if (p[0] != opcode || site + 5 + rel != expected)
        {
            Log("coop: unexpected code at 0x%08X; not patched", static_cast<unsigned>(site));
            return false;
        }
        uint8_t code[5] = {opcode};
        int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
        std::memcpy(code + 1, &newRel, sizeof(newRel));
        return WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code));
    }

    // The return addresses into game code found on the stack from sp up (call sites, newest first).
    size_t FormatGameStack(const uint32_t* sp, char* list, size_t size)
    {
        size_t n = 0;
        list[0] = '\0';
        int found = 0;
        for (int i = 0; i < 512 && found < 14 && n + 12 < size; i++)
        {
            uint32_t v = 0;
            if (!Guarded([&] { v = sp[i]; }))
                break;
            if (v < 0x401005 || v >= 0xC50000)
                continue;
            auto call = reinterpret_cast<const uint8_t*>(v);
            bool isCall = false;
            Guarded([&] { isCall = call[-5] == 0xE8 || call[-6] == 0xFF || call[-2] == 0xFF || call[-3] == 0xFF; });
            if (!isCall)
                continue;
            n += std::snprintf(list + n, size - n, " %08X", v);
            found++;
        }
        return n;
    }

    // fatalAssert(file, line, fmt, ...) (0x401F50) formats into a stack buffer and writes to NULL;
    // nothing reaches a log. Log it first (with the game's call stack and both player units and
    // their thinks: cPlayerThink.cpp:1022 is a think whose owner has another think), then crash
    // the same way.
#ifdef _MSC_VER
    uint32_t s_assertEsi; // ESI at the fatalAssert call: the asserting object in cPlayerThink's checks (0x4FADD0)
#else
    // Named for Hook_FatalAssertEntry's asm, which only basic asm may reference in a naked function.
    __attribute__((used)) uint32_t s_assertEsi asm("biorand_coop_assertEsi");
    __attribute__((used)) void __cdecl Hook_FatalAssert(const char* file, int line, const char* fmt, ...) asm("biorand_coop_fatalAssert");
#endif

    void __cdecl Hook_FatalAssert(const char* file, int line, const char* fmt, ...)
    {
        char msg[512];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(msg, sizeof(msg), fmt != nullptr ? fmt : "", args);
        va_end(args);
        char stack[400];
#ifdef _MSC_VER
        auto ret = static_cast<const uint32_t*>(_AddressOfReturnAddress());
        auto from = reinterpret_cast<uintptr_t>(_ReturnAddress());
#else
        // The slot below the first stack argument (a variadic __cdecl keeps its arguments where the
        // caller put them); see Hook_SceneForRoom in room.cpp for why not __builtin_frame_address.
        auto ret = reinterpret_cast<const uint32_t*>(reinterpret_cast<uintptr_t>(&file) - sizeof(uint32_t));
        auto from = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
#endif
        FormatGameStack(ret, stack, sizeof(stack));
        Log("coop: GAME ASSERT %s:%d: %s (from 0x%08X); stack:%s", file != nullptr ? file : "?", line, msg,
            static_cast<unsigned>(from - 5), stack);
        Guarded([&]
        {
            auto obj = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(s_assertEsi));
            auto owner = ReadAt<uint8_t*>(obj, 4);
            Log("coop:   esi %p (vt %08X, +4 %p: vt %08X think %p scene %p)", obj, ReadAt<uint32_t>(obj, 0), owner,
                owner != nullptr ? ReadAt<uint32_t>(owner, 0) : 0, owner != nullptr ? ReadAt<void*>(owner, 0x67B8) : nullptr,
                owner != nullptr ? ReadAt<void*>(owner, kUnitScene) : nullptr);
        });
        Guarded([&]
        {
            auto players = *reinterpret_cast<uint8_t**>(kPlayerManager);
            if (players == nullptr)
                return;
            for (size_t slot : {kPlayerControlled, kPlayerPartner})
            {
                auto unit = ReadAt<uint8_t*>(players, slot);
                auto think = unit != nullptr ? ReadAt<uint8_t*>(unit, 0x67B8) : nullptr;
                auto owner = think != nullptr ? ReadAt<uint8_t*>(think, 4) : nullptr;
                Log("coop:   sPlayer+0x%02X unit %p vt %08X think %p (vt %08X, owner %p, state %d)", static_cast<unsigned>(slot), unit,
                    unit != nullptr ? ReadAt<uint32_t>(unit, 0) : 0, think, think != nullptr ? ReadAt<uint32_t>(think, 0) : 0, owner,
                    think != nullptr ? ReadAt<int32_t>(think, 8) : -1);
            }
        });
        *static_cast<volatile int*>(nullptr) = 1234;
    }

    // fatalAssert's entry jumps here: keeps ESI, then the logger.
#ifdef _MSC_VER
    __declspec(naked) void Hook_FatalAssertEntry()
    {
        __asm {
            mov s_assertEsi, esi
            jmp Hook_FatalAssert
        }
    }
#else
    __attribute__((naked)) void Hook_FatalAssertEntry()
    {
        asm("movl %esi, biorand_coop_assertEsi\n\t"
            "jmp biorand_coop_fatalAssert");
    }
#endif

    // First-chance access violations in game code: logs EIP and the return addresses found on the
    // stack (the game's own crash leaves nothing in the log). A few per run.
    LONG CALLBACK CrashLogger(EXCEPTION_POINTERS* e)
    {
        static volatile LONG s_logged;
        if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
            return EXCEPTION_CONTINUE_SEARCH;
        uintptr_t eip = e->ContextRecord->Eip;
        if (eip < 0x401000 || eip >= 0xC50000 || InterlockedIncrement(&s_logged) > 6)
            return EXCEPTION_CONTINUE_SEARCH;
        char list[400];
        FormatGameStack(reinterpret_cast<const uint32_t*>(e->ContextRecord->Esp), list, sizeof(list));
        Log("coop: CRASH access violation at 0x%08X (%s 0x%08X) eax=%08X ecx=%08X; stack:%s", static_cast<unsigned>(eip),
            e->ExceptionRecord->ExceptionInformation[0] ? "write" : "read",
            static_cast<unsigned>(e->ExceptionRecord->ExceptionInformation[1]), static_cast<unsigned>(e->ContextRecord->Eax),
            static_cast<unsigned>(e->ContextRecord->Ecx), list);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    // Every call of startGameOver (0x5ADCA0) in the game: the player think's deaths (0x4FED6D,
    // 0x5037F1, 0x503A31, 0x503B98), the script's GameOver op (0x56F264), 0x57FD50, the up-cut
    // (0x65DD58) and 0x48278E. Logged with the caller, so a game over that nobody expects (M7: the
    // guest entering sh1e after the train crash) says where it came from.
    constexpr uintptr_t kStartGameOverSites[] = {0x48278E, 0x4FED6D, 0x5037F1, 0x503A31, 0x503B98, 0x56F264, 0x57FD50, 0x65DD58};
    constexpr uintptr_t kUpCutTimeoutSite = 0x65DD58;
    void __fastcall Hook_StartGameOver(void* mgr, void* /*edx*/, void* unit, int cause)
    {
#ifdef _MSC_VER
        auto site = reinterpret_cast<uintptr_t>(_ReturnAddress()) - 5;
#else
        auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - 5;
#endif
        auto players = Global<uint8_t>(kPlayerManager);
        const char* who = "another unit";
        if (players != nullptr && unit == ReadAt<void*>(players, kPlayerControlled))
            who = "the controlled player";
        else if (players != nullptr && unit == ReadAt<void*>(players, kPlayerPartner))
            who = "the partner";
        // The up-cut panel's own timeout (0x65D3E0): on the guest the TimeAttack timer only shows the
        // host's, whose running out ends the game on both PCs (M8).
        if (site == kUpCutTimeoutSite && StoryTimerFollows())
        {
            Log("coop: game over requested by 0x%08X for %s (cause %d): refused, the host's timer decides", static_cast<unsigned>(site), who, cause);
            return;
        }
        Log("coop: game over requested by 0x%08X for %s (cause %d)", static_cast<unsigned>(site), who, cause);
        reinterpret_cast<StartGameOverFn>(kStartGameOver)(mgr, unit, cause);
    }

    // Script op 0x27 SetEnemyFlag (0x577970): yields (0 = run again next frame) while our spawn owns
    // 0x59C320's load state, so it can't finish with our resources and set its own flag.
    constexpr uintptr_t kOpSetEnemyFlag = 0x577970;
    constexpr uintptr_t kOpSetEnemyFlagSlot = 0xCD57D8 + 0x27 * 12;
    using ScriptOpFn = int(__cdecl*)(uint8_t* thread);
    uint32_t s_setEnemyFlagYields;
    int __cdecl Hook_SetEnemyFlagOp(uint8_t* t)
    {
        if (s_spawnOwnsLoad && !s_pendingSpawns.empty())
        {
            if (s_setEnemyFlagYields++ % 300 == 0)
                Log("coop: sync: script SetEnemyFlag waits: a synced enemy flag is loading its resources");
            return 0;
        }
        return reinterpret_cast<ScriptOpFn>(kOpSetEnemyFlag)(t);
    }

    // --- Only the host writes the save file (M9 policy; M11: the clear save and every other write) ------
    // cSaveManager (*0xDCC018 + 0x20) runs one op at a time from its dispatch 0x6133D0: op 1 0x612AD0
    // (a new, empty file: all 20 slots blank), op 2 0x612C40 (deletes the file: 0x8B3170 -> 0x8B35C0,
    // ISteamRemoteStorage vtable +0xC FileDelete), ops 3/4 0x613080 (opSave: a slot, a copy, the whole
    // file 0x15 for the options, 0x18 all slots) and op 5/6 (load). Ops 1, 3 and 4 write the whole save
    // file (0x8B3280) from this PC's mirror at +0x23A7C8, op 2 deletes it. A guest that joined from
    // the title screen never read the file, so its mirror shows every slot as "No Data" (seen after the
    // ending, M11); a write from there would replace the shared save with blanks. On one PC both
    // instances share the Steam account's data0.bin. opSave itself only writes while the save header's
    // owner (+0xA0/+0xA4) is this Steam user (0x612600), else result 5 and no write. On the guest the
    // three dispatch calls refuse every write op the same way: result (+0x0C) 5, step (+0x08) 0, so the
    // op ends next frame and the screen shows its own failure.
    constexpr uintptr_t kSaveOpCreate = 0x612AD0, kSaveOp2 = 0x612C40, kSaveOpSave = 0x613080;
    constexpr uintptr_t kSaveOpCreateSite = 0x6133E0, kSaveOp2Site = 0x6133E8, kSaveOpSaveSite = 0x6133F0;
    constexpr size_t kSaveMgrOp = 0x04, kSaveMgrStep = 0x08, kSaveMgrResult = 0x0C, kSaveMgrSlot = 0x10;
    constexpr int32_t kSaveResultRefused = 5; // as opSave's owner check (0x612600)
    using SaveOpFn = void(__fastcall*)(uint8_t* mgr);

    bool GuestNoSave() { return GetConfig().session && !IsHost(); }

    void RefusedSaveOp(uint8_t* mgr, uintptr_t orig)
    {
        if (!GuestNoSave() || ReadAt<int32_t>(mgr, kSaveMgrStep) != 1)
        {
            reinterpret_cast<SaveOpFn>(orig)(mgr);
            return;
        }
        Log("coop: sync: save op %d (slot %d) refused: only the host writes the save file in co-op", ReadAt<int32_t>(mgr, kSaveMgrOp),
            ReadAt<int32_t>(mgr, kSaveMgrSlot));
        WriteAt<int32_t>(mgr, kSaveMgrResult, kSaveResultRefused);
        WriteAt<int32_t>(mgr, kSaveMgrStep, 0);
        StoryNoteOnlyHostSaves();
    }
    void __fastcall Hook_SaveOpCreate(uint8_t* mgr) { RefusedSaveOp(mgr, kSaveOpCreate); }
    void __fastcall Hook_SaveOp2(uint8_t* mgr) { RefusedSaveOp(mgr, kSaveOp2); }
    void __fastcall Hook_SaveOpSave(uint8_t* mgr) { RefusedSaveOp(mgr, kSaveOpSave); }

    // The game's own save captures the game with 0x6136D0 too (its only callers, in the save op
    // 0x613080): the players' nodes are put right first (FixPlayerNodes), or the save has the same
    // partner missing as a resync had.
    constexpr uintptr_t kSaveCaptureSites[] = {0x6131E1, 0x6131F9};
    void __fastcall Hook_SaveCapture(uint8_t* mgr, void* /*edx*/, int slot)
    {
        Guarded([&] { FixPlayerNodes("save"); });
        reinterpret_cast<CaptureFn>(kCapture)(mgr, slot);
    }

    // After the ending (M11): the staff roll is room phase 16 and the results phase 17 (update 0x5CF4C0,
    // called only from 0x60B7C6; screens +0x08 results, +0x0C/+0x10 unlocks, +0x14, step +0x18). When it
    // returns 1 its caller bumps a game-state counter (0x59CEC0) and pops the phase (0x60A330): the Save
    // Game list is the phase under it, room phase 6, so skipping phase 17's last screen doesn't skip the
    // list (tried). M11: on the guest a slot failed ("Failed to save game.") and Esc, "Return to title
    // screen without saving?" Yes went to the title.
    //
    // M12: the list is a uGUISave (DTI 0xDD0974 "uGUISave", vtable 0xCE07E0). Its update (vtable +0x20,
    // slot 0xCE0800 = 0x5D2A70) runs a page by mode +0x3E8 with step +0x3EC: 1 setup (0x5D31D0; the
    // save point sSaveManager +0x28 == 0x0C is the clear save), 2 fade in (0x5D3400), 3 the first page
    // (0x5D2E00), 4 the list, 6 the save worker (0x5D3C00 -> 0x5D1D00), 9 "Return to title screen
    // without saving?" (0x5D3010: Yes -> 10), 10 fade out (0x5D3100: then 0x0B when +0x3E4 is set,
    // else 0x0C, close), 0x0B to the title (0x5D3B50: sArea +0x28 changeArea(0xDCC140)). On the guest
    // the clear save's screen goes from page 3 straight to page 10 with +0x3E4 set: the game's own
    // "return to title without saving", without showing the list. Only a save screen reaches page 3
    // (the title's Load Game goes 2 -> 7), and the save point 0x0C is set only for the clear save.
    constexpr uintptr_t kSaveScreenUpdateSlot = 0xCE0800, kSaveScreenUpdate = 0x5D2A70;
    constexpr size_t kSaveScreenMode = 0x3E8, kSaveScreenStep = 0x3EC, kSaveScreenToTitle = 0x3E4;
    constexpr size_t kSaveManagerSavePoint = 0x28;
    constexpr uint8_t kSavePointClear = 0x0C;
    using SaveScreenFn = void(__fastcall*)(uint8_t* screen);

    void __fastcall Hook_SaveScreen(uint8_t* screen)
    {
        Guarded([&]
        {
            auto mgr = Global<uint8_t>(kSaveManager);
            if (!GuestNoSave() || mgr == nullptr || ReadAt<uint8_t>(mgr, kSaveManagerSavePoint) != kSavePointClear ||
                ReadAt<int32_t>(screen, kSaveScreenMode) != 3 || ReadAt<int32_t>(screen, kSaveScreenStep) != 0)
                return;
            WriteAt<uint8_t>(screen, kSaveScreenToTitle, 1);
            WriteAt<int32_t>(screen, kSaveScreenMode, 10);
            WriteAt<int32_t>(screen, kSaveScreenStep, 0);
            Log("coop: sync: the clear save's Save Game list: only the host saves in co-op; to the title without saving here");
            StoryNoteOnlyHostSaves();
        });
        reinterpret_cast<SaveScreenFn>(kSaveScreenUpdate)(screen);
    }

    // The title at boot (0x5EBAD0, state +0x27C): state 0x14 reads the save file (op 6); result 3 (no
    // file) goes to 0x15, "Create save data?" (0x5EAB80, jumped to from 0x5EBBE9), whose Yes requests op 1
    // (0x613BE0 from 0x5EAA40) and, refused on the guest, ended in "Failed to create save data" (0x18 ->
    // state 6) at every boot of a guest PC without data0.bin (M11 review). The guest answers No for the
    // player: the "No" path of 0x16 (0x5EC388: the title menu's 0x881860(0x0B, 0) on +0x360, state 6),
    // with no message and no write. (Not reached in game here: both instances share one data0.bin.)
    // The site is the title switch's tail jump (`pop esi; jmp 0x5EAB80`).
    constexpr uintptr_t kTitleCreatePrompt = 0x5EAB80, kTitleCreatePromptSite = 0x5EBBE9;
    constexpr uintptr_t kTitleMenuSet = 0x881860; // __thiscall(menu, 0x0B, 0), ret 8
    constexpr size_t kTitleState = 0x27C, kTitleMenu = 0x360;
    using TitleFn = void(__fastcall*)(uint8_t* title);

    void __fastcall Hook_TitleCreatePrompt(uint8_t* title)
    {
        if (!GuestNoSave())
        {
            reinterpret_cast<TitleFn>(kTitleCreatePrompt)(title);
            return;
        }
        Log("coop: sync: no save file on this PC: not created (the co-op guest never writes the save file)");
        if (auto menu = ReadAt<void*>(title, kTitleMenu))
            reinterpret_cast<void(__thiscall*)(void*, uint32_t, uint32_t)>(kTitleMenuSet)(menu, 0x0B, 0);
        WriteAt<int32_t>(title, kTitleState, 6);
    }

    void InstallSaveGuard()
    {
        int n = 0;
        n += PatchCall(kSaveOpCreateSite, kSaveOpCreate, reinterpret_cast<void*>(&Hook_SaveOpCreate)) ? 1 : 0;
        n += PatchCall(kSaveOp2Site, kSaveOp2, reinterpret_cast<void*>(&Hook_SaveOp2)) ? 1 : 0;
        n += PatchCall(kSaveOpSaveSite, kSaveOpSave, reinterpret_cast<void*>(&Hook_SaveOpSave)) ? 1 : 0;
        int captures = 0;
        for (auto site : kSaveCaptureSites)
            captures += PatchCall(site, kCapture, reinterpret_cast<void*>(&Hook_SaveCapture)) ? 1 : 0;
        int screens = PatchCall(kTitleCreatePromptSite, kTitleCreatePrompt, reinterpret_cast<void*>(&Hook_TitleCreatePrompt), 0xE9) ? 1 : 0;
        {
            auto slot = reinterpret_cast<uintptr_t*>(kSaveScreenUpdateSlot);
            void* hook = reinterpret_cast<void*>(&Hook_SaveScreen);
            if (*slot == kSaveScreenUpdate && WriteMemory(slot, &hook, sizeof(hook)))
                screens++;
        }
        Log("coop: save guard (%s): write ops %d/3, clear-save list and create prompt %d/2, the players' nodes before a save %d/2",
            IsHost() ? "host: saves as usual" : "guest: never writes", n, screens, captures);
    }

    // ---- M19: the start caption together, Load Game in step (caption_sync.h) ---------------------------
    // sRoomControl's start step (0x60EA10, state +0x120): state 0 calls 0x60F710 (from 0x60EA2F), which sets
    // up the room's start and opens the start caption (0x60F760: sGUIMessage::openTimed 0x5D5080 at 0x60F8E0,
    // id sRoomControl +0x138) and returns true; state 1 (0x60FCE0) waits until the caption is closed, then
    // the room plays (states 2..6). The hook holds state 0 (returns false: the step runs again next frame)
    // until both games are there.
    constexpr uintptr_t kRoomStartCaptionSite = 0x60EA2F, kRoomStartCaption = 0x60F710;
    constexpr size_t kRoomStartState = 0x120;
    using RoomStartCaptionFn = bool(__thiscall*)(void*);
    // uGUIInGameMessage at *(sGUIMessage +0x3B0): +0x284 phase (0 the text typing, 5 the full text held for
    // +0x294 s, 6/7 closed), +0x2AF "show again" (0 = phase 5's end closes it).
    constexpr uintptr_t kGuiMessage = 0xE2DAA4;
    constexpr size_t kGuiInGameMessage = 0x3B0, kMsgPhase = 0x284, kMsgHoldLeft = 0x294, kMsgAgain = 0x2AF;

    uint64_t s_lastLateMs;
    float s_lateFrameMs = 16.7f; // the late frame's time (a moving average): the guest's take-in time

    sync::CaptionSync& Caption()
    {
        Follow(); // the same role as the follow's (reset together)
        return s_caption;
    }
    sync::LoadFollow& LoadF()
    {
        Follow();
        return s_loadFollow;
    }

    uint8_t* CaptionMessage()
    {
        auto gui = Global<uint8_t>(kGuiMessage);
        return gui != nullptr ? ReadAt<uint8_t*>(gui, kGuiInGameMessage) : nullptr;
    }

    int RoomStartState()
    {
        auto rc = Global<uint8_t>(kRoomControl);
        return rc != nullptr && CurrentArea() == Area::Game ? ReadAt<int32_t>(rc, kRoomStartState) : -1;
    }

    // Closes the start caption now, as its own end does: phase 5 with no hold time left and "show again"
    // off; its next update hides the text (0x5BD980) and goes to 6, then 7, and the room starts (measured:
    // the room plays 0.15 s after, instead of 9 s). False = no caption on screen yet.
    bool CloseCaptionNow()
    {
        auto msg = CaptionMessage();
        if (msg == nullptr || RoomStartState() != 1)
            return false;
        int32_t phase = ReadAt<int32_t>(msg, kMsgPhase);
        if (phase != 0 && phase != 5)
            return false;
        WriteAt<uint8_t>(msg, kMsgAgain, 0);
        WriteAt<float>(msg, kMsgHoldLeft, 0.0f);
        WriteAt<int32_t>(msg, kMsgPhase, 5);
        Log("coop: sync: start caption closed (it was in phase %d)", phase);
        return true;
    }

    void ApplyCaption(const sync::CaptionOut& o)
    {
        if (o.log != nullptr)
            Log("coop: sync: caption %u: %s", s_caption.Serial(), o.log);
        if (o.release)
            Log("coop: sync: caption %u: released (tick %llu)", s_caption.Serial(), static_cast<unsigned long long>(NowMs64()));
        if (o.send)
        {
            auto bytes = sync::Encode(o.message);
            if (!net::SendReliable(static_cast<uint16_t>(o.type), bytes.data(), bytes.size()))
                Log("coop: sync: caption: sending 0x%03X failed", static_cast<unsigned>(o.type));
        }
        if (o.skip)
            s_captionSkipPending = !CloseCaptionNow();
        // The host opened its caption alone (the guest never came): a load the guest didn't follow joins it
        // by the record at the first playable frame, as before.
        if (o.release && IsHost() && s_caption.Stage() == sync::CaptionStage::Done)
            s_loadFollow.Reset();
    }

    void ResetCaption(const char* why)
    {
        if (!s_followInit)
            return;
        ApplyCaption(s_caption.Reset(why));
        s_loadFollow.Reset();
        s_captionSkipPending = false;
        s_loadRecord.clear();
    }

    // Host, aInGameStart mode 1: the record being loaded, from the save mirror slot the title's load chose
    // (sSaveManager +0x24, the slot applySlot loads). Not a capture: the game isn't set up for one before
    // its first playable frame (the save function crashed at 0x522AF0 from the room start's step).
    bool TakeLoadRecord()
    {
        auto save = SaveObject();
        auto mgr = Global<uint8_t>(kSaveManager);
        s_loadRecord.clear();
        if (save == nullptr || mgr == nullptr)
            return false;
        int32_t slot = ReadAt<int32_t>(mgr, kSaveManagerSlot);
        if (slot < 0 || slot >= 20)
        {
            Log("coop: sync: load: no slot to send (sSaveManager +0x24 = %d): the record joins at the first playable frame", slot);
            return false;
        }
        const uint8_t* record = save + kSaveMirror + static_cast<size_t>(slot) * kRecordSize;
        s_loadRecord.assign(record, record + kRecordSize);
        Log("coop: sync: load: the game loads slot %d's record", slot);
        return true;
    }

    // Host, a followed load (the guest's ack): the record of the game it loads goes to the guest (the
    // session starts at the first playable frame without another one).
    bool SendLoadRecord()
    {
        if (s_loadRecord.size() != kRecordSize || s_loadFollow.RecordSent())
            return false;
        if (s_session == nullptr)
            s_session = std::make_unique<sync::SyncSession>(MakeConfig());
        sync::Outbox out;
        s_session->SendSave(s_loadRecord.data(), s_loadRecord.size(), out);
        Send(out);
        s_loadFollow.OnRecordSent();
        Log("coop: sync: load %u: its record (%zu bytes) sent to the guest", s_loadFollow.Serial(), s_loadRecord.size());
        s_loadRecord.clear();
        return true;
    }

    // The room start reached its caption (every frame while held). True = hold.
    bool CaptionReached()
    {
        if (!Opt().sync || !s_followInit)
            return false;
        auto& c = Caption();
        if (net::GetState() != net::State::Connected)
        {
            if (c.Holding())
                ResetCaption("not connected: the caption opens");
            return false;
        }
        if (c.Stage() == sync::CaptionStage::Expected)
            ApplyCaption(c.OnLocalReached(NowMs64(), static_cast<uint32_t>(s_lateFrameMs * 0.5f)));
        return c.Holding();
    }

    // The start caption just opened (state 0's step returned true). A guest's mid-game join closes it at
    // once (SkipJoinCaption): the host sits frozen until this load reports back, and the caption is this
    // game's alone. The close runs from the late frame (CloseCaptionNow needs state 1: the step sets it
    // after this returns).
    void JoinCaptionOpened()
    {
        if (!Opt().sync || IsHost())
            return;
        auto& c = Caption();
        if (!sync::SkipJoinCaption(sync::Player::Guest, s_join == Join::Loading, JoinHoldPending(), c.Stage()))
            return;
        s_captionSkipPending = true;
        Log("coop: sync: joining the host's game: its start caption skipped here (the host is frozen for us; tick %llu)",
            static_cast<unsigned long long>(NowMs64()));
    }

    bool __fastcall Hook_RoomStartCaption(void* roomControl, void* /*edx*/)
    {
        bool hold = false;
        Guarded([&] {
            hold = CaptionReached();
            if (!hold && s_followInit && s_caption.Holding())
                ResetCaption("the room start goes on: the hold is dropped");
        });
        if (hold)
            return false;
        bool opened = reinterpret_cast<RoomStartCaptionFn>(kRoomStartCaption)(roomControl);
        if (opened)
            Guarded([] { JoinCaptionOpened(); });
        return opened;
    }

    // Late frame: the caption's handshake, the delayed close, the end of the vote.
    void CaptionTick(Area area)
    {
        uint64_t now = NowMs64();
        if (s_lastLateMs != 0)
        {
            uint64_t dt = now - s_lastLateMs;
            if (dt < 200)
                s_lateFrameMs = s_lateFrameMs * 0.9f + static_cast<float>(dt) * 0.1f;
        }
        s_lastLateMs = now;
        if (!s_followInit)
            return;
        ApplyCaption(s_caption.Update(now));
        if (s_captionSkipPending && (RoomStartState() >= 2 || area != Area::Game || CloseCaptionNow()))
            s_captionSkipPending = false;
        if (s_caption.Showing() && (RoomStartState() >= 2 || area == Area::Title))
        {
            s_caption.OnClosed();
            Log("coop: sync: caption %u: closed here (vote over)", s_caption.Serial());
        }
    }

    void OnCaptionMessage(sync::SyncMessage type, const std::vector<uint8_t>& payload)
    {
        sync::JoinSignal m;
        if (!sync::Decode(payload, m))
        {
            Log("coop: sync: caption message 0x%03X malformed", static_cast<unsigned>(type));
            return;
        }
        if (type == sync::SyncMessage::CaptionReady && IsHost())
            LoadF().OnGuestCaptionReady(m.serial);
        ApplyCaption(Caption().OnRemote(type, m, net::RttMs(), NowMs64()));
    }

    void InstallSyncHooks()
    {
        if (!GetConfig().session)
            return;
        InstallSaveGuard();
        AddVectoredExceptionHandler(1, CrashLogger);
        {
            constexpr uintptr_t kFatalAssert = 0x401F50;
            const uint8_t expected[] = {0x81, 0xEC, 0x80, 0x03, 0x00, 0x00};
            if (std::memcmp(reinterpret_cast<const void*>(kFatalAssert), expected, sizeof(expected)) == 0)
            {
                uint8_t jump[5] = {0xE9};
                int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_FatalAssertEntry) - (kFatalAssert + 5));
                std::memcpy(jump + 1, &rel, 4);
                Log("coop: fatalAssert logger: %s", WriteMemory(reinterpret_cast<void*>(kFatalAssert), jump, 5) ? "ok" : "failed");
            }
        }
        if (!Opt().sync)
            return;
        int n = 0;
        for (auto site : kItemPickupSites)
            n += PatchCall(site, kItemPickup, reinterpret_cast<void*>(&Hook_ItemPickup)) ? 1 : 0;
        int m = 0;
        for (auto site : kItemPutSites)
            m += PatchCall(site, kItemPut, reinterpret_cast<void*>(&Hook_ItemPut)) ? 1 : 0;
        Log("coop: sync: pickup call sites hooked %d/4, drop call sites %d/2", n, m);
        {
            auto slot = reinterpret_cast<uintptr_t*>(kTitleUpdateSlot);
            void* hook = reinterpret_cast<void*>(&Hook_TitleUpdate);
            bool ok = *slot == kTitleUpdate && WriteMemory(slot, &hook, sizeof(hook));
            Log("coop: sync: title screen update hooked (the new-game follow): %s", ok ? "ok" : "FAILED");
        }
        Log("coop: sync: room start hooked (the start caption together, M19): %s",
            PatchCall(kRoomStartCaptionSite, kRoomStartCaption, reinterpret_cast<void*>(&Hook_RoomStartCaption)) ? "ok" : "FAILED");
        int g = 0;
        for (auto site : kStartGameOverSites)
            g += PatchCall(site, kStartGameOver, reinterpret_cast<void*>(&Hook_StartGameOver)) ? 1 : 0;
        Log("coop: game over call sites hooked %d/%zu", g, sizeof(kStartGameOverSites) / sizeof(kStartGameOverSites[0]));
        {
            auto slot = reinterpret_cast<void**>(kOpSetEnemyFlagSlot);
            int ok = 0;
            if (reinterpret_cast<uintptr_t>(*slot) == kOpSetEnemyFlag)
            {
                void* hook = reinterpret_cast<void*>(&Hook_SetEnemyFlagOp);
                ok = WriteMemory(slot, &hook, sizeof(hook)) ? 1 : 0;
            }
            Log("coop: sync: SetEnemyFlag op serialized with the enemy flag spawns: %d/1", ok);
        }
        InstallEnemyHooks();
        InstallStoryHooks();
    }

    void OnFollowMessage(uint16_t type, const std::vector<uint8_t>& payload)
    {
        sync::Outbox out;
        switch (static_cast<sync::SyncMessage>(type))
        {
        case sync::SyncMessage::NewGame:
        {
            sync::NewGame m;
            if (IsHost() || !sync::Decode(payload, m))
                break;
            Area area = CurrentArea();
            bool canStart = Opt().join && area == Area::Title && (s_join == Join::Idle || s_join == Join::WaitSave) &&
                            !s_guestLoadPending && !s_slotBorrowed;
            if (canStart)
            {
                // Started from the late frame once the title shows a menu (PumpFollow).
                s_pendingFollow.active = true;
                s_pendingFollow.m = m;
                s_pendingFollow.sinceMs = NowMs64();
                s_pendingFollow.lastEscMs = 0;
                Log("coop: sync: the host started a new game (%u, difficulty %u): starting it here too once the title shows a menu",
                    m.serial, m.difficulty);
            }
            else
            {
                Follow().OnNewGame(m, false, out);
                Log("coop: sync: the host started a new game (%u), but this game can't follow it (%s): the host's save record will join it",
                    m.serial, area != Area::Title ? "not on the title screen" : "a load is running");
            }
            break;
        }
        case sync::SyncMessage::NewGameAck:
        {
            sync::NewGameAck a;
            if (!IsHost() || !sync::Decode(payload, a))
                break;
            Follow().OnAck(a);
            Log("coop: sync: the guest %s new game %u", a.following ? "follows" : "can't follow", a.serial);
            if (!a.following && a.serial == Caption().Serial())
                ResetCaption("the guest doesn't follow: the caption is this game's own");
            break;
        }
        case sync::SyncMessage::LoadGame:
        {
            sync::NewGame m;
            if (IsHost() || !sync::Decode(payload, m))
                break;
            bool canFollow = Opt().join && !s_guestLoadPending && !s_slotBorrowed && s_join != Join::Loading;
            s_pendingFollow.active = false;
            if (LoadF().OnLoadGame(m, canFollow, out))
            {
                Caption().Expect(m.serial);
                Log("coop: sync: the host loads a saved game (%u): loading its record here too; both start at the caption", m.serial);
            }
            else
                Log("coop: sync: the host loads a saved game (%u), but this game can't follow it now: its record joins it later", m.serial);
            break;
        }
        case sync::SyncMessage::LoadGameAck:
        {
            sync::NewGameAck a;
            if (!IsHost() || !sync::Decode(payload, a))
                break;
            LoadF().OnAck(a);
            Log("coop: sync: the guest %s load %u", a.following ? "follows" : "can't follow", a.serial);
            if (LoadF().Stage() == sync::LoadStage::Following)
                SendLoadRecord();
            if (!a.following && a.serial == Caption().Serial())
                ResetCaption("the guest doesn't follow the load: its record joins at the first playable frame");
            break;
        }
        case sync::SyncMessage::CaptionReady:
        case sync::SyncMessage::CaptionGo:
        case sync::SyncMessage::CaptionVote:
        case sync::SyncMessage::CaptionSkip: OnCaptionMessage(static_cast<sync::SyncMessage>(type), payload); break;
        case sync::SyncMessage::OpeningSkip:
        {
            sync::OpeningSkip k;
            if (!sync::Decode(payload, k))
                break;
            if (s_openingVote.OnRemote(k, out) == sync::OpeningSkipAction::PressEsc)
            {
                StoryPressEsc(k.kind == sync::OpeningSkipKind::Skip ? "the opening skipped by vote (the host's decision)" : "the opening skipped by vote");
                s_openingRetry.OnSkip(static_cast<uint32_t>(NowMs64()));
            }
            else if (k.kind == sync::OpeningSkipKind::Vote)
                Log("coop: sync: the other player votes for skipping the opening");
            break;
        }
        default: break;
        }
        Send(out);
    }

    // Guest: a NewGame that waits for the title's menu (see PendingFollow).
    void PumpFollow(Area area)
    {
        if (!s_pendingFollow.active)
            return;
        sync::Outbox out;
        auto& p = s_pendingFollow;
        uint64_t now = NowMs64();
        int32_t state = area == Area::Title && s_titleObject != nullptr ? ReadAt<int32_t>(s_titleObject, kTitleState) : -1;
        if (area != Area::Title || now - p.sinceMs > 20000 || s_join == Join::Loading || s_join == Join::ToTitle)
        {
            p.active = false;
            Follow().OnNewGame(p.m, false, out);
            Send(out);
            Log("coop: sync: new game %u not followed (%s, title state 0x%X): the host's save record will join it", p.m.serial,
                area != Area::Title ? "the title screen closed" : "no menu on the title screen in 20 s", state);
            return;
        }
        if (state == kTitleStart || state == kTitleMainMenu)
        {
            p.active = false;
            if (!Follow().OnNewGame(p.m, true, out) || !StartFollowedNewGame(p.m.difficulty))
            {
                Send(out);
                return;
            }
            Send(out);
            // Everything before the host's NewGame belongs to the game before (the channel is ordered).
            s_session.reset();
            s_join = Join::Idle;
            s_inbox.Clear();
            s_pendingRecord.clear();
            s_recordAsked = false;
            s_openingRetry.Reset();
            s_openingVote.Reset(p.m.serial);
            Caption().Expect(p.m.serial);
            Log("coop: sync: new game %u started here as on the host (difficulty %u, from title state 0x%X, %llu ms): the opening plays on both",
                p.m.serial, p.m.difficulty, state, static_cast<unsigned long long>(now - p.sinceMs));
            return;
        }
        // Before "Start Game" (the logos, the attract demo: states below 7) Esc goes on to it.
        if (state >= 0 && state < kTitleStart && now - p.lastEscMs > 800)
        {
            p.lastEscMs = now;
            StoryPressEsc("the host started a new game: ending the title's attract demo");
        }
    }

    // #176: a guest linked to a host follows the host's game: its own New Game and Load Game are refused
    // (the fail sound), and the attract demo doesn't start (the idle timer's own pause bit). All of it
    // comes back when the connection drops.
    constexpr size_t kTitleIdleTimerFlags = 0x29C; // cTimer +0x10 at title +0x28C: 1 running, 2 expired, 4 paused
    constexpr uint32_t kTimerPaused = 4;
    constexpr uintptr_t kPlaySound = 0x5EECC0;     // int __cdecl(int id)
    constexpr int kFailSound = 0x805;
    bool s_attractPausedByUs;

    void __fastcall Hook_TitleUpdate(uint8_t* title)
    {
        s_titleObject = title;
        int32_t before = ReadAt<int32_t>(title, kTitleState);
        reinterpret_cast<TitleFn>(kTitleUpdate)(title);
        int32_t after = ReadAt<int32_t>(title, kTitleState);
        bool linked = !IsHost() && net::GetState() == net::State::Connected;
        if (invite::TitleRefusesChoice(before, after, linked))
        {
            WriteAt<int32_t>(title, kTitleState, before);
            reinterpret_cast<int(__cdecl*)(int)>(kPlaySound)(kFailSound);
            Log("coop: title: %s refused: this game follows the host's (it comes back when the connection drops)",
                after == invite::kTitleNewGame ? "New Game" : "Load Game");
        }
        uint32_t timer = ReadAt<uint32_t>(title, kTitleIdleTimerFlags);
        if (invite::AttractOff(after, linked) && (timer & kTimerPaused) == 0)
        {
            WriteAt<uint32_t>(title, kTitleIdleTimerFlags, timer | kTimerPaused);
            s_attractPausedByUs = true;
            Log("coop: title: the attract demo is off while linked to the host");
        }
        else if (s_attractPausedByUs && !linked)
        {
            // In any title state: the bit is only ours (the game leaves it clear), and the link can drop
            // while the guest is in the main menu.
            WriteAt<uint32_t>(title, kTitleIdleTimerFlags, timer & ~kTimerPaused);
            s_attractPausedByUs = false;
            Log("coop: title: the attract demo is back (not linked)");
        }
    }

    bool SyncInOpening() { return Opt().sync && s_followInit && Follow().InOpening() && s_join != Join::Synced && !s_caption.OwnsEsc(); }

    // M19: the start caption of a followed start owns Esc (held: ignored; shown: a skip vote).
    bool SyncCaptionOwnsEsc() { return Opt().sync && s_followInit && s_caption.OwnsEsc(); }

    void SyncCaptionEsc()
    {
        if (!s_followInit)
            return;
        if (!s_caption.Showing())
        {
            Log("coop: sync: Esc ignored: waiting for the other player at the start caption");
            return;
        }
        ApplyCaption(s_caption.OnLocalVote());
    }

    void SyncOpeningEsc(uint32_t /*storyNow*/)
    {
        if (s_openingRetry.Active())
        {
            // The skip was decided and the other game has left the opening: this one's Esc skips here.
            StoryPressEsc("Esc: the opening's skip was decided already: skipping it here");
            return;
        }
        sync::Outbox out;
        auto action = s_openingVote.OnLocalVote(static_cast<uint32_t>(NowMs64()), out);
        Send(out);
        if (action == sync::OpeningSkipAction::PressEsc)
        {
            StoryPressEsc("the opening skipped by vote (both players)");
            s_openingRetry.OnSkip(static_cast<uint32_t>(NowMs64()));
        }
        else
            Log("coop: sync: Esc: skip vote for the opening%s", IsHost() ? (s_openingVote.Voted(sync::Player::Guest) ? "" : "; passes alone in 5 s") : "; the host decides");
    }

    int SyncJoinState() { return static_cast<int>(s_join); }

    void SyncSlotTick()
    {
        if (!s_slotBorrowed && !s_guestLoadPending)
            return;
        Guarded([] { SlotTick(CurrentArea()); });
    }

    void SyncSessionEnded()
    {
        s_followInit = false; // its player (host / guest) is the next session's
    }

    void SyncJoinResumed()
    {
        // #176: a guest on its title asks for our game when it sees our room; that ask can cross the
        // join record already on its way and then wait out the freeze in the inbox (seen: the guest
        // loaded our game a second time right after the resume).
        if (IsHost() && s_session != nullptr)
        {
            s_session->HoldSaveRequests(NowMs64());
            enhanced::Log("coop: sync: resumed after a join: requests for our game are dropped for 3 s (the guest has it)");
        }
    }

    // Test (bot CoopTest 11, #176): a New Game straight from an idle title screen (state 7 or the main
    // menu), as title state 0x31 starts it: saves ~20 s of menu keys per test cycle.
    void SyncDebugNewGame(int difficulty)
    {
        // Without a session the title isn't hooked (single-player stays untouched): the caller (the test
        // harness, which reads the title state from outside) makes sure it is idle then.
        if (CurrentArea() != Area::Title)
        {
            Log("coop: debug new game: not on the title screen");
            return;
        }
        int32_t state = s_titleObject != nullptr ? ReadAt<int32_t>(s_titleObject, kTitleState) : kTitleStart;
        if (state != kTitleStart && state != kTitleMainMenu)
        {
            Log("coop: debug new game: the title isn't idle (state 0x%X)", state);
            return;
        }
        bool ok = StartFollowedNewGame(static_cast<uint8_t>(difficulty));
        Log("coop: debug new game (difficulty %d) from title state 0x%X: %s", difficulty, state, ok ? "started" : "failed");
    }

    int SyncArea()
    {
        switch (CurrentArea())
        {
        case Area::Title: return 1;
        case Area::InGameStart: return 2;
        case Area::Game: return 3;
        default: return 0;
        }
    }

    void SyncGoToTitle(const char* why)
    {
        auto area = Global<void>(kArea);
        Area a = CurrentArea();
        if (area == nullptr || (a != Area::Game && a != Area::InGameStart))
            return;
        Log("coop: going to the title screen: %s", why);
        auto vtable = *reinterpret_cast<void* const* const*>(area);
        reinterpret_cast<ChangeAreaFn>(vtable[kAreaChangeAreaSlot])(area, reinterpret_cast<const void*>(kAreaTitleDti));
    }
    int SyncNewGameState() { return s_followInit ? static_cast<int>(Follow().Stage()) : 0; }

    bool SyncQueueMessage(uint16_t type, const std::vector<uint8_t>& payload)
    {
        if (type == static_cast<uint16_t>(combat::CombatMessage::GameOver))
        {
            combat::GameOver m;
            // M6: with story sync on, GameOverPolicy decides (one game over per death, host's choice).
            int story = Opt().sharedDeath ? StoryRemoteGameOver(payload) : -1;
            if (story == 0)
                return true;
            if (combat::Decode(payload, m) && m.reason == combat::GameOverReason::PlayerDied && Opt().sharedDeath)
            {
                Log("coop: the other player (%s) died: game over here too", m.character == 2 ? "Billy" : "Rebecca");
                // Only while we are in a game: a game over that arrives on the title screen or while
                // loading must not end the next game.
                if (CurrentArea() == Area::Game)
                    s_remoteGameOver = true;
            }
            return true;
        }
        if (EnemyQueueMessage(type, payload))
            return true;
        if (JoinOnMessage(type, payload)) // #176: JoinHold / JoinReady / JoinResume, as they come
            return true;
        if (StoryQueueMessage(type, payload))
            return true;
        if (!sync::IsSyncMessage(type))
            return false;
        // M14: the new-game follow and the opening's skip vote are handled as they come, outside the
        // session (which doesn't run yet). This is the game thread (OnLateFrame's receive).
        if (type == static_cast<uint16_t>(sync::SyncMessage::NewGame) || type == static_cast<uint16_t>(sync::SyncMessage::NewGameAck) ||
            type == static_cast<uint16_t>(sync::SyncMessage::OpeningSkip) ||
            (type >= static_cast<uint16_t>(sync::SyncMessage::LoadGame) && type <= static_cast<uint16_t>(sync::SyncMessage::CaptionSkip)))
        {
            if (Opt().sync)
                Guarded([&] { OnFollowMessage(type, payload); });
            return true;
        }
        if (Opt().sync)
            QueueBounded(s_inbox, type, true, payload, "sync");
        return true;
    }

    // Every frame (late): connection changes, the guest's load from the title screen, status.
    void SyncOnLateFrame()
    {
        if (!Opt().sync)
            return;
        Guarded([&]
        {
            bool connected = net::GetState() == net::State::Connected;
            if (!connected || s_connection != net::ConnectionCount())
            {
                if (s_session != nullptr || s_join != Join::Idle)
                    ResetSession(connected ? "new connection" : "disconnected");
                ResetCaption(connected ? "new connection" : "disconnected");
                s_connection = connected ? net::ConnectionCount() : 0;
                s_connectedAtMs = 0;
                if (!connected)
                    s_inbox.Clear();
            }
            Area area = CurrentArea();
            // M14, between games: back on the title screen the game this session synced is over (game
            // over, quit, the ending). The next game joins again (newgame_sync.h). Before M14 the
            // session ran on, and the guest never joined the next game (the host sent no record).
            if (sync::BetweenGames(area == Area::Title, s_join == Join::Synced, s_guestLoadPending))
            {
                ResetSession("back on the title screen: that game is over");
                Follow().Reset();
            }
            else if (area == Area::Title && Follow().Stage() == sync::FollowStage::Started)
                Follow().Reset();
            if (area != s_lastArea)
            {
                // Host: a New Game starts (aInGameStart, mode 0): offer it to the guest. A load (mode 1)
                // joins by the save record, as before.
                auto gameState = Global<uint8_t>(kGameState);
                if (IsHost() && area == Area::InGameStart && gameState != nullptr)
                {
                    int32_t mode = ReadAt<int32_t>(gameState, kGameStateMode);
                    // Messages from the game before are void (the guest's answer to this one comes after).
                    s_inbox.Clear();
                    if (s_session != nullptr || s_join != Join::Idle)
                        ResetSession("a new game starts");
                    Follow().Reset();
                    ResetCaption("a game starts");
                    if (mode == 0 && connected && Opt().join)
                    {
                        sync::Outbox out;
                        uint8_t difficulty = static_cast<uint8_t>(ReadAt<int32_t>(gameState, kGameStateDifficulty));
                        Follow().OnHostNewGame(difficulty > 2 ? 1 : difficulty, out);
                        s_openingRetry.Reset();
                        s_openingVote.Reset(Follow().Serial());
                        Caption().Expect(Follow().Serial());
                        Send(out);
                        Log("coop: sync: new game %u (difficulty %u) started here: offered to the guest", Follow().Serial(), difficulty);
                    }
                    else if (mode == 1 && connected && Opt().join && TakeLoadRecord())
                    {
                        // M19: a Load Game: the guest loads the same game; both start at the caption.
                        sync::Outbox out;
                        uint32_t serial = Follow().NextLoadSerial();
                        LoadF().OnHostLoad(serial, out);
                        Caption().Expect(serial);
                        Send(out);
                        Log("coop: sync: load %u started here: offered to the guest (its record goes out at the start caption)", serial);
                    }
                }
                s_lastArea = area;
            }
            if (area != Area::Title)
                s_titleObject = nullptr;
            if (!IsHost())
                PumpFollow(area);
            if (SyncInOpening())
            {
                sync::Outbox out;
                auto now32 = static_cast<uint32_t>(NowMs64());
                if (s_openingVote.Update(now32, out) == sync::OpeningSkipAction::PressEsc)
                {
                    StoryPressEsc("the host's skip vote for the opening passed alone after 5 s");
                    s_openingRetry.OnSkip(now32);
                }
                Send(out);
                // Review O1: the opening's movie (aInGameStart) still plays here after the skip: the press
                // fell into its fade-in. Again, once a second.
                if (s_openingRetry.Due(now32, area == Area::InGameStart))
                    StoryPressEsc("the opening still plays here after its skip (again)");
            }
            else
                s_openingRetry.Reset();
            if (area == Area::Game)
                PumpSpawns();
            else if (!s_pendingSpawns.empty() || s_spawnOwnsLoad)
            {
                // A spawn that waited belongs to the game that just ended (game over, title, load).
                enhanced::Log("coop: sync: dropping %zu waiting enemy flag(s): the game area ended", s_pendingSpawns.size());
                DropPendingSpawns();
            }
            // Shared death: our room phase went to 14 by itself (our player died).
            if (Opt().sharedDeath)
            {
                auto rc = Global<uint8_t>(kRoomControl);
                int phase = area == Area::Game && rc != nullptr ? ReadAt<int32_t>(rc, 0xCC) : -1;
                if (phase != kPhaseDead)
                {
                    if (area != Area::Game)
                    {
                        s_gameOverSent = false;
                        s_remoteGameOver = false;
                    }
                }
                else if (!s_gameOverSent && connected && StoryLocalDeath(Opt().character == PlayerCharacter::Billy ? 2 : 1))
                    s_gameOverSent = true; // M6: GameOverPolicy sent PlayerDied + GameOver
                else if (!s_gameOverSent && connected)
                {
                    s_gameOverSent = true;
                    combat::GameOver m;
                    m.reason = combat::GameOverReason::PlayerDied;
                    m.character = Opt().character == PlayerCharacter::Billy ? 2 : 1;
                    m.frame = static_cast<uint32_t>(NowMs64());
                    auto bytes = combat::Encode(m);
                    bool ok = net::SendReliable(static_cast<uint16_t>(combat::CombatMessage::GameOver), bytes.data(), bytes.size());
                    Log("coop: our player died: game over sent to the other player (%s)", ok ? "ok" : "send failed");
                }
            }
            SlotTick(area);
            if (s_join == Join::ToTitle && area == Area::Title && !s_pendingRecord.empty())
                StartGuestLoad("on the title screen");
            if (connected && !IsHost() && Opt().join && (s_join == Join::Idle || s_join == Join::WaitSave) &&
                Follow().Stage() != sync::FollowStage::Following)
            {
                if (s_session == nullptr)
                {
                    s_session = std::make_unique<sync::SyncSession>(MakeConfig());
                    s_session->SetArrange(View());
                    enhanced::Log("coop: sync: connected; waiting for the host's game");
                }
                s_join = Join::WaitSave;
                // M14: a guest back on its title while the host plays on (it quit, or it connected
                // late) asks for the record once; a host on its title too ignores it (its next game
                // starts by NewGame or sends the record anyway).
                // #176: not while a join hold is on (the host sends its record already); and only after
                // 3 s on the title with this connection (a host in a game sends its join record at once).
                if (s_connectedAtMs == 0)
                    s_connectedAtMs = NowMs64();
                if (area == Area::Title && !s_recordAsked && enhanced::coop::RemotePlayerRoom() >= 0 && !JoinHoldPending() &&
                    !JoinFrozen() && NowMs64() - s_connectedAtMs > 3000)
                {
                    s_recordAsked = true;
                    sync::ResyncRequest q;
                    q.blocks.push_back(sync::BlockId{sync::BlockKind::Save, 0, 0});
                    sync::Outbox out;
                    sync::Post(out, sync::SyncMessage::ResyncRequest, q);
                    Send(out);
                    enhanced::Log("coop: sync: on the title screen: asked the host for its game (it sends it if it plays)");
                }
                // The guest at the title screen starts the game from the host's record.
                if (area == Area::Title && ReceiveRecord(NowMs64()))
                    StartGuestLoad("from the title screen");
            }
            // M14 (bug 2): an event or a movie in the room has no playable frames, but its enemies'
            // states and deaths still go across (a kill can start the event that waits for it).
            if (!s_playableFrame && s_join == Join::Synced && s_session != nullptr && area == Area::Game)
            {
                auto rc = Global<uint8_t>(kRoomControl);
                EnemyOnEventFrame(rc != nullptr ? ReadAt<int32_t>(rc, 0xCC) : -1, LocalRoom());
            }
            s_playableFrame = false;
            CaptionTick(area);
            UpdateStatusText();
        });
    }

    void SyncedStep(const sync::GameFrame& g, uint64_t now);

    // Playable frames: the sync step.
    void SyncOnPlayable()
    {
        s_playableFrame = true;
        if (s_remoteGameOver)
        {
            s_remoteGameOver = false;
            auto players = Global<uint8_t>(kPlayerManager);
            auto local = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
            auto mgr = Global<void>(kGameOverManager);
            if (local != nullptr && mgr != nullptr && !s_gameOverSent)
            {
                s_gameOverSent = true; // don't send it back
                reinterpret_cast<StartGameOverFn>(kStartGameOver)(mgr, local, 0);
                Log("coop: game over started (the other player died)");
            }
        }
        if (!Opt().sync || net::GetState() != net::State::Connected || s_connection != net::ConnectionCount())
            return;
        uint64_t now = NowMs64();
        sync::GameFrame g;
        if (!ReadFrame(g))
            return;
        switch (s_join)
        {
        case Join::Idle:
        case Join::WaitSave:
            if (IsHost())
            {
                std::vector<uint8_t> record;
                bool followed = Follow().HostStartsWithoutRecord();
                bool loaded = LoadF().HostStartsWithoutRecord();
                StartSession(g, followed ? "the guest followed this new game" : loaded ? "the guest loaded this game at the start caption" : "connected");
                if (followed)
                    enhanced::Log("coop: sync: the guest played the same opening: no save record (both games are fresh)");
                else if (loaded)
                    enhanced::Log("coop: sync: the guest loaded the same record at the start caption: no join freeze");
                else if (Opt().join)
                {
                    if (!CaptureRecord(record))
                    {
                        enhanced::Log("coop: sync: save manager busy; join snapshot later");
                        s_session.reset();
                        s_join = Join::Idle;
                        s_out.clear();
                        return;
                    }
                    // #176: JoinHold (sent now) comes before the record: the host freezes until the
                    // guest has loaded it and both resume together.
                    enhanced::coop::JoinHostBegin();
                    // The record goes first: the guest replaces its game with it, then takes the
                    // FlagFull and BagState that Start queued.
                    sync::Outbox first;
                    s_session->SendSave(record.data(), record.size(), first);
                    for (auto& m : s_out)
                        first.push_back(std::move(m));
                    s_out = std::move(first);
                    enhanced::Log("coop: sync: join snapshot captured (%zu bytes) and sent", record.size());
                }
                Send(s_out);
            }
            else if (!Opt().join)
            {
                StartSession(g, "connected, join snapshot off");
                Send(s_out);
            }
            else if (Follow().GuestStartsWithoutRecord())
            {
                StartSession(g, "followed the host's new game");
                Send(s_out);
            }
            else if (s_session != nullptr && ReceiveRecord(now))
                StartGuestLoad("joining the host's game");
            return;
        case Join::ToTitle:
            return;
        case Join::Loading:
            if (!s_loadSawOtherArea)
                return;
            RestoreSlot();
            s_guestLoadPending = false;
            StartSession(g, "the host's game is loaded");
            Send(s_out);
            // #176: the host holds for us: freeze here and tell it (both resume on its JoinResume).
            enhanced::coop::JoinGuestLoaded();
            break;
        case Join::Synced:
            break;
        }
        SyncedStep(g, now);
    }

    // M16: a frame of an inventory or map that doesn't pause the game (the other player is in this
    // room): the synced step runs as on a playable frame, so the shared state, the room and the enemy
    // messages (states, hits, grabs) are taken in and applied every frame instead of piling up.
    void SyncOnLiveMenu()
    {
        if (s_join != Join::Synced || s_session == nullptr || !Opt().sync || net::GetState() != net::State::Connected ||
            s_connection != net::ConnectionCount())
            return;
        sync::GameFrame g;
        if (!ReadFrame(g))
            return;
        s_playableFrame = true;
        SyncedStep(g, NowMs64());
    }

    bool SyncRemoteGameOverPending() { return s_remoteGameOver; }

    size_t SyncInboxCount() { return s_inbox.Count(); }

    // The synced part of a playable frame (SyncOnPlayable) or of a running menu's frame (SyncOnLiveMenu).
    void SyncedStep(const sync::GameFrame& g, uint64_t now)
    {
        s_session->SetArrange(View());
        s_session->OnLocalFrame(g, now, s_out);
        uint16_t room = LocalRoom();
        if (room != s_lastRoom && room != sync::kNoRoom)
        {
            s_lastRoom = room;
            SendSnapshotsFor(s_session->OnLocalRoom(room, s_out), s_out);
        }
        if (s_dropTestWanted)
        {
            s_dropTestWanted = false;
            auto players = Global<uint8_t>(kPlayerManager);
            auto local = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
            auto put = Global<void>(kItemPutManager);
            if (local != nullptr && put != nullptr)
            {
                // What the inventory's drop does (0x5E4B84): sItemPut::put through the same hook.
                int32_t item[2] = {kDropTestItem, 1};
                float pos[3] = {ReadAt<float>(local, 0x40), ReadAt<float>(local, 0x44), ReadAt<float>(local, 0x48)};
                float rot[3] = {0, 0, 0};
                Hook_ItemPut(put, nullptr, item, pos, rot);
            }
        }
        if (s_resyncWanted)
        {
            s_resyncWanted = false;
            sync::ResyncRequest q;
            q.blocks.push_back(sync::BlockId{sync::BlockKind::Save, 0, 0});
            s_session->LocalEvent(s_out, [&](sync::RoomSync&, sync::Outbox& o) { sync::Post(o, sync::SyncMessage::ResyncRequest, q); });
            enhanced::Log("coop: sync: asked the host for a hard resync");
        }
        // M6: a replayed trigger's script must start before the flag changes the peer's run made
        // (they follow TriggerFired on the ordered channel): the inbox waits one frame after a replay.
        if (!StoryDeferSyncInbox())
            ProcessInbox(now);
        Send(s_out);
        if (!s_pendingRecord.empty() && !IsHost())
            StartGuestLoad("hard resync");
        if (s_join == Join::Synced && s_session != nullptr)
            EnemyOnPlayable(LocalRoom());

        uint32_t now32 = static_cast<uint32_t>(now);
        if (now32 - s_lastLogMs >= 5000 && Opt().netLog)
        {
            s_lastLogMs = now32;
            const auto& st = s_session->Stats();
            enhanced::Log("coop: sync: sent %u received %u | flags applied %u bags %u nodes %u rooms %u snapshots %u | "
                         "blocks sent %u received %u requests %u | mismatches %u | flags %016llX",
                         st.sent, st.received, s_flagOpsApplied, s_bagWrites, s_nodeOps, s_roomsApplied, s_snapshotsSent,
                         st.blocksSent, st.blocksReceived, st.requestsSent, s_session->Desync().Stats().mismatches,
                         static_cast<unsigned long long>(s_session->Flags().Hash()));
        }
    }

    // After a local door: the room left was stored by its teardown.
    void SyncOnRoomChanged() {}

    const char* SyncStatus() { return s_status; }

    void SyncHealth(char* out, size_t size)
    {
        std::snprintf(out, size, "sync inbox %zu (overflows %u) spawns %zu record %zu",
                      s_inbox.Count(), static_cast<unsigned>(s_inbox.Stats().overflows), s_pendingSpawns.size(),
                      s_pendingRecord.size());
    }

    bool SyncActive() { return s_session != nullptr && s_join == Join::Synced; }

    int SyncPlayerRoom(bool self)
    {
        if (!SyncActive())
            return -1;
        auto p = self ? s_session->Self() : sync::Other(s_session->Self());
        uint16_t room = s_session->Rooms().Ownership().RoomOf(p);
        return room == sync::kNoRoom ? -1 : room;
    }

    void SyncDropTest() { s_dropTestWanted = true; }

    void SyncRequestResync()
    {
        if (IsHost())
        {
            Log("coop: sync: resync is the guest's menu item");
            return;
        }
        s_resyncWanted = true;
    }

    // Debug: flips a flag with a raw write that the diff doesn't see (the shadow is updated too),
    // so only this PC has it: a desync that the hash exchange must find and heal.
    void SyncDesyncTest(int flag)
    {
        auto flags = Global<uint8_t>(kFlagManager);
        if (flags == nullptr || s_session == nullptr)
            return;
        bool value = !sync::GetBit(flags + kFlagBits, static_cast<uint16_t>(flag));
        reinterpret_cast<SetFlagFn>(kSetFlagRaw)(flags, static_cast<uint32_t>(flag), value ? 1 : 0);
        sync::GameFrame g;
        if (ReadFrame(g))
            s_session->Rebase(g);
        Log("coop: sync: desync test: flag 0x%03X set to %d on this PC only (not sent)", flag, value ? 1 : 0);
    }
}
