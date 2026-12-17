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
#include "../coop/box_sync.h"
#include "../coop/caption_sync.h"
#include "../coop/newgame_sync.h"
#include "../coop/pause_death.h"
#include "../coop/sync_session.h"
#include "../coop/team_stats.h"
#include "../coop/transport.h"
#include "../deathreload.h"
#include "../guard.h"
#include "../hook.h"
#include "../loader.h"
#include "../log.h"
#include "game/area/aGame.h"
#include "game/area/aInGameStart.h"
#include "game/area/aTitle.h"
#include "game/config/sGameConfig.h"
#include "game/arrange/sArrange.h"
#include "game/chara/player/sPlayer.h"
#include "game/chara/player/think/cPlayerThink.h"
#include "game/chara/sGameChara.h"
#include "game/event/cEventCmd.h"
#include "game/flag/sFlagManager.h"
#include "game/game_info/sGameInfo.h"
#include "game/gui/save/uGUISave.h"
#include "game/gui/sGameGUI.h"
#include "game/gui/sub/sSubMenu.h"
#include "game/gui/title/uGUITitle.h"
#include "game/gui/uGameGUI.h"
#include "game/item/sItem.h"
#include "game/item/sItemPut.h"
#include "game/item/uItem.h"
#include "game/room/sRoomControl.h"
#include "game/save/sSaveManager.h"
#include "game/scene/sSceneInfo.h"
#include "game/script/sEventScript.h"
#include "game/sound/sBH0Sound.h"
#include "game/system/sGameOver.h"
#include "mt/sArea.h"

#include <cstdarg>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <optional>
#include <vector>

namespace enhanced::coop
{
    ::game::chara::uItem* __fastcall Hook_CreateItem(::game::chara::sItemPut* self, void* edx, int32_t* item, float* pos, float* rot);
    void __fastcall Hook_TitleMove(::game::gui::uGUITitle* title);
}

namespace
{
    namespace sync = enhanced::coop::sync;
    namespace net = enhanced::coop::net;
    namespace combat = enhanced::coop::combat;
    namespace death = enhanced::coop::death;
    using enhanced::coop::PlayerCharacter;

    // Hook sites: the calls of sItemPut::DeleteItem and sItemPut::CreateItem.
    constexpr uintptr_t kDeleteItem = 0x4DE730;      // sItemPut::DeleteItem
    constexpr uintptr_t kDeleteItemSites[] = {0x5D85C6, 0x5D8CB0, 0x5E67A0, 0x5E69B8};
    constexpr uintptr_t kCreateItem = 0x4DE500;         // sItemPut::CreateItem
    constexpr uintptr_t kCreateItemSites[] = {0x5E4B84, 0x581B53};
    constexpr int32_t kDropTestItem = 38;             // F5 drop test (what B picked up in sh02)


    // Save records.
    constexpr uintptr_t kStoreGameData = 0x6136D0;         // hooked: cSaveManager::storeGameData
    constexpr size_t kRecordSize = ::game::save::cSaveManager::kRecordSize;







    constexpr uint32_t kCollisionHeld = 0x300;        // +0x16EC 0x100 / 0x200: the damage and grab states
    constexpr uint32_t kStatusHeld = 0x1C0;           // what the damage states' release 0x516440 clears (puppet_held.h)

    // Shared death (M6 groundwork): combat_format.h GameOver 0x1D5 (reason PlayerDied, the
    // character), reliable. Sent when this PC's room phase becomes 14 (cRoomPhaseDead) by itself;
    // the other PC then starts its game over the way the player's death does.
    constexpr int kPhaseDead = 14;
    constexpr int kPhaseMessage = 2;                  // cRoomPhaseMessage: a message or a choice
    constexpr int kPhaseSubScreen = 5;                // the item screen (a take prompt) or the inventory
    constexpr int kPhaseSave = 6;                     // cRoomPhaseSave: the save screen
    constexpr uint8_t kClearSavePoint = 0x0C;         // sSaveManager::mSavePoint of the clear save's list

    // The game is over here: the staff roll, the results, or the clear save's list after them (open items day, 16 Dec 2026).
    bool InEnding()
    {
        auto rc = ::game::room::sRoomControl::m_instance;
        if (rc == nullptr)
            return false;
        int phase = rc->mPhases.mPhase;
        if (phase == sync::kPhaseStaffRoll || phase == sync::kPhaseResults)
            return true;
        auto sm = ::game::save::sSaveManager::m_instance;
        return phase == kPhaseSave && sm != nullptr && sm->mSavePoint == kClearSavePoint;
    }
    constexpr uintptr_t kInitGameOver = 0x5ADCA0;    // hooked at its call sites: sGameOver::initGameOver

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
        auto area = ::mt::sArea::mpInstance;
        if (area == nullptr)
            return Area::Other;
        uint32_t count = area->mCount;
        if (count == 0 || count > 8)
            return Area::Other;
        for (int i = static_cast<int>(count) - 1; i >= 0; i--)
        {
            auto a = area->mpAreas[i];
            if (a == nullptr)
                continue;
            switch (ReadAt<uintptr_t>(a, 0))
            {
            case ::game::area::aTitle::kVtable: return Area::Title;
            case ::game::area::aInGameStart::kVtable: return Area::InGameStart;
            case ::game::area::aGame::kVtable: return Area::Game;
            default: break;
            }
        }
        return Area::Other;
    }

    bool IsBilly(const ::game::chara::uPlayerBase* unit)
    {
        auto vt = *reinterpret_cast<const uintptr_t*>(unit);
        return vt == ::game::chara::uPlayerBase::kBillyVtable || vt == ::game::chara::uPlayerBase::kBillyDemoVtable;
    }

    int RoomOfUnit(const ::game::chara::uCharaBase* unit)
    {
        auto scene = unit->mpScene;
        return scene != nullptr ? scene->mRoom : -1;
    }

    // The loaded scene of `room` (in-use bit +0x04 set): the scene of that room, else one whose base room (arrange
    // list) it is (the shared state names rooms by their list: tr07 for tr1f), or null.
    ::game::scene::SceneInfo* LoadedScene(int room)
    {
        auto si = ::game::scene::sSceneInfo::m_instance;
        if (si == nullptr)
            return nullptr;
        ::game::scene::SceneInfo* byBase = nullptr;
        for (auto scene : si->mpScenes)
            if (scene != nullptr && (scene->mFlags & 1) != 0)
            {
                if (scene->mRoom == room)
                    return scene;
                if (scene->mBaseRoom == room && byBase == nullptr)
                    byBase = scene;
            }
        return byBase;
    }

    bool RoomLoaded(int room) { return LoadedScene(room) != nullptr; }

    // The arrange list of `room`: a variant's nodes are in its base room's list (tr1e 30 -> tr06 6, tr1f 31 -> tr07
    // 7, tr21 33 -> tr0f 15). The loaded scene's base room, else the room table's (ArrangeView::SetListRoom).
    uint16_t ListRoomOf(uint16_t room)
    {
        auto scene = LoadedScene(room);
        if (scene != nullptr && scene->mBaseRoom >= 0 && scene->mBaseRoom < sync::kRoomCount)
            return static_cast<uint16_t>(scene->mBaseRoom);
        int base = room < sync::kRoomCount ? enhanced::BaseRoom(room) : -1;
        return base >= 0 && base < sync::kRoomCount ? static_cast<uint16_t>(base) : room;
    }

    // The room key of the shared room state (ownership, PlayerRoom, node events, room snapshots and hashes): the
    // arrange list the unit's room keeps its nodes in. Ownership used to go by the room a player stands in (tr1e 30)
    // and the lists by the base room (tr06 6): a variant's hand-off sent its own empty list, the players' list room
    // was hashed (its nodes lag the live units: resyncs), and a node event's owner check named the variant.
    uint16_t ListRoomOfUnit(const ::game::chara::uCharaBase* unit)
    {
        auto scene = unit != nullptr ? unit->mpScene : nullptr;
        if (scene == nullptr || scene->mRoom < 0 || scene->mRoom >= sync::kRoomCount)
            return sync::kNoRoom;
        if (scene->mBaseRoom >= 0 && scene->mBaseRoom < sync::kRoomCount)
        {
            static int s_mismatchLogs;
            if (enhanced::BaseRoom(scene->mRoom) != scene->mBaseRoom && s_mismatchLogs++ < 4)
                enhanced::Log("coop: sync: room %d's scene keeps its nodes in list %d, the room table says %d", scene->mRoom,
                             scene->mBaseRoom, enhanced::BaseRoom(scene->mRoom));
            return static_cast<uint16_t>(scene->mBaseRoom);
        }
        return static_cast<uint16_t>(scene->mRoom);
    }

    // A loaded uItem of `room` whose node is `slot`.
    ::game::chara::uItem* FindItemUnit(int room, int slot)
    {
        auto gc = ::game::chara::sGameChara::m_instance;
        if (gc == nullptr)
            return nullptr;
        for (const auto& e : gc->mUnits)
        {
            auto unit = e.mpUnit;
            if (unit == nullptr || ReadAt<uintptr_t>(unit, 0) != ::game::chara::uItem::kVtable)
                continue;
            auto scene = unit->mpScene;
            if (unit->mArrangeSlot == slot && scene != nullptr && (scene->mRoom == room || scene->mBaseRoom == room))
                return static_cast<::game::chara::uItem*>(unit);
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
    uint64_t s_recordEscMs;      // guest: the last Esc while the host's record waits for a playable frame
    sync::PickupGuard s_pickupGuard; // the other player took an item while our take screen was open (room_sync.h)
    ::game::chara::cBaggage::Slot s_playBag[7]; // our own bag on the last frame of normal play (room phase 1)
    struct BagReturn
    {
        uint8_t character;
        uint32_t proposal;
        sync::ItemStack item;
    };
    std::deque<BagReturn> s_bagReturns;
    uint64_t s_nextBagReturnMs;
    bool s_recordEscLogged;
    bool s_loadSawOtherArea;
    std::vector<uint8_t> s_pendingRecord; // guest: received record, applied at a safe point
    // Borrowed slot (guest load / host capture), restored afterwards.
    std::vector<uint8_t> s_slotBackup;
    int32_t s_slotBackupIndex = -1;
    int s_borrowedSlot = -1;  // the slot borrowed (the session's spare slot then: the config can change before the restore)
    bool s_slotBorrowed;
    bool s_guestLoadPending;     // LoadRecord ran; the borrowed slot goes back once the game area returns
    // The reload after a death (pause_death.h): LoadRecord's game comes from the other player's record (its slot here is
    // the spare one), the host's DeathReload serial, the guest's hidden title while the host reloads.
    bool s_nextGameFromRecord;
    bool s_gameFromRecord;
    uint32_t s_deathReloadSerial;
    death::TitleHold s_deathHold;
    bool s_deathArmed;           // guest: this game over's title hold is armed
    uint64_t s_titleSinceMs;     // when the title became this game's area
    bool s_titleAfterGameOver;   // ... after a game over (the host may be reloading its last save)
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
    uint64_t s_saveAskPendingMs; // host, review S2: the guest's ask whose capture failed (the save manager busy), since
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
    constexpr uintptr_t kTitleMoveSlot = 0xCE2A28, kTitleMove = 0x5EBAD0; // hooked: uGUITitle::move
    constexpr int32_t kTitleStart = 7, kTitleMainMenu = 0x20;
    ::game::gui::uGUITitle* s_titleObject;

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
    // setEnemyAsync keeps one load state for every caller (sFlagManager::mLoadState) and, once the loads it
    // asked for are done, sets the flag of whichever call comes next. So our spawn and a script's
    // SetEnemyFlag (op 0x27) must not overlap: ours waits while the state is the script's, and the op
    // yields while it is ours (Hook_EvCmdSetEnemyFlag). M10 review.
    bool s_spawnOwnsLoad;

    // Drops the waiting spawns. A load we started is given up: its state goes back to idle, so a
    // later SetEnemyFlag asks for its own resources again instead of finishing ours.
    void ReleaseSpawnLoad()
    {
        if (s_spawnOwnsLoad)
        {
            if (auto flags = ::game::flag::sFlagManager::m_instance)
                flags->mLoadState = 0;
            s_spawnOwnsLoad = false;
        }
    }

    std::optional<sync::BagWrite> s_heldBags[2]; // FlushHeldBags, below
    void DropPendingSpawns()
    {
        s_pendingSpawns.clear();
        ReleaseSpawnLoad();
        for (auto& h : s_heldBags)
            h.reset();
    }

    // A spawn (setEnemyAsync, ours or a script's SetEnemyFlag) loads a character's resources for the weapon its
    // bag has equipped, and its set step looks them up again by the weapon equipped then. A remote bag write that
    // changes that weapon in between left Billy's unit without motions: ResourcePtr.h:181 from 0x50DFFB, after
    // tr08's Demo 2 with the spectating guest in the room (16 Dec 2026). Such a write waits here (the latest per
    // character) until no load is in flight (FlushHeldBags); ReadFrame shows it meanwhile, as for s_pendingSpawns.
    void WriteBag(const sync::BagWrite& w);
    void FlushHeldBags(bool force)
    {
        auto flags = ::game::flag::sFlagManager::m_instance;
        if (!force && flags != nullptr && flags->mLoadState != 0)
            return;
        for (auto& h : s_heldBags)
            if (h)
            {
                auto w = *h;
                h.reset();
                WriteBag(w);
            }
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
        s_saveAskPendingMs = 0;
        s_pendingFollow.active = false;
        s_pickupGuard = {};
        DropPendingSpawns();
        enhanced::coop::EnemyReset(why);
    }

    sync::ArrangeView* View()
    {
        auto arr = ::game::arrange::sArrange::m_instance;
        if (arr == nullptr)
            return nullptr;
        auto arrange = reinterpret_cast<uint8_t*>(arr); // ArrangeView reads the nodes as bytes
        auto first = static_cast<uint16_t>(arr->mFirstDynamic);
        if (s_view == nullptr || s_view->NodePtr(0) != arrange + sync::kArrangeNodeBase || s_view->FirstDynamicSlot() != first)
        {
            s_view = std::make_unique<sync::ArrangeView>(arrange, sync::kArrangeSize, first);
            s_view->SetListRoom(&ListRoomOf);
        }
        // The players' own nodes stay out of every room sent and taken (ArrangeView::SetPlayerSlots).
        int32_t slots[2] = {-1, -1};
        if (auto players = ::game::chara::sPlayer::m_instance)
        {
            if (players->mpControlled != nullptr)
                slots[0] = players->mpControlled->mArrangeSlot;
            if (players->mpPartner != nullptr)
                slots[1] = players->mpPartner->mArrangeSlot;
        }
        s_view->SetPlayerSlots(slots[0], slots[1]);
        return s_view.get();
    }

    // The game's free lists, linked through node +0x00. Slots below 1000 on +0x24FA4, others on +0x24FA8.
    sync::FreeList GameFreeList()
    {
        sync::FreeList f;
        f.take = [](uint16_t slot)
        {
            auto a = ::game::arrange::sArrange::m_instance;
            int32_t& head = slot < 1000 ? a->mFreeLoc : a->mFreeFix;
            int32_t prev = -1, s = head;
            for (int guard = 0; s >= 0 && s < sync::kArrangeNodes && guard < sync::kArrangeNodes; guard++)
            {
                int32_t next = a->mNodes[s].mNext;
                if (s == slot)
                {
                    if (prev < 0)
                        head = next;
                    else
                        a->mNodes[prev].mNext = next;
                    return;
                }
                prev = s;
                s = next;
            }
            enhanced::Log("coop: sync: slot %u was not on its free list", slot);
        };
        f.release = [](uint16_t slot)
        {
            auto a = ::game::arrange::sArrange::m_instance;
            int32_t& head = slot < 1000 ? a->mFreeLoc : a->mFreeFix;
            a->mNodes[slot].mNext = head;
            head = slot;
        };
        return f;
    }

    bool ReadFrame(sync::GameFrame& g)
    {
        auto flags = ::game::flag::sFlagManager::m_instance;
        auto items = ::game::chara::sItem::m_instance;
        if (flags == nullptr || items == nullptr)
            return false;
        // While an enemy flag waits for its resources (PumpSpawns), the session's shadow already
        // holds the new value but the game doesn't yet: the frame shows the waiting value, or
        // OnLocalFrame would send the old one back to the other player as a local change (and
        // the new one again once the spawn completes, which can spawn the enemy twice there).
        static uint8_t s_frameFlags[sync::kFlagBytes];
        std::memcpy(s_frameFlags, flags->mBits, sizeof(s_frameFlags));
        for (const auto& p : s_pendingSpawns)
            sync::SetBit(s_frameFlags, p.id, p.value != 0);
        g.flags = s_frameFlags;
        for (int c = 0; c < 2; c++)
            g.bags[c] = s_heldBags[c] ? s_heldBags[c]->bag
                                      : sync::BagData::From(reinterpret_cast<const uint8_t*>(&items->mBags[c]), items->mToggle[c]);
        // HP isn't compared: the puppet's HP is the remote HP shown with a delay, so it would
        // always differ for a moment. PlayerState carries HP.
        g.hp[0] = g.hp[1] = 0;
        return true;
    }

    uint16_t LocalRoom()
    {
        auto players = ::game::chara::sPlayer::m_instance;
        auto local = players != nullptr ? players->mpControlled : nullptr;
        int room = local != nullptr ? RoomOfUnit(local) : -1;
        return room >= 0 && room < sync::kRoomCount ? static_cast<uint16_t>(room) : sync::kNoRoom;
    }
    // The shared room state's key of this player's room (ListRoomOfUnit).
    uint16_t LocalListRoom()
    {
        auto players = ::game::chara::sPlayer::m_instance;
        return ListRoomOfUnit(players != nullptr ? players->mpControlled : nullptr);
    }

    sync::SyncConfig MakeConfig()
    {
        sync::SyncConfig c;
        c.self = IsHost() ? sync::Player::Host : sync::Player::Guest;
        c.local = Opt().character == enhanced::coop::PlayerCharacter::Billy ? net::Character::Billy : net::Character::Rebecca;
        // Enemy flag n gates the records of a room whose flagA (record +0x0C) is n - 0x312. In a variant (tr1e) the
        // records are in the base room's list (before, the variant's empty list: always a raw write there).
        c.enemyFlagInRoom = [](uint16_t flag)
        {
            auto view = View();
            uint16_t room = LocalListRoom();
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

    ::game::save::cSaveManager* SaveObject()
    {
        auto mgr = ::game::save::sSaveManager::m_instance;
        return mgr != nullptr ? mgr->mpSave : nullptr;
    }

    void BorrowSlot(::game::save::cSaveManager* save, int slot)
    {
        // Borrowed already (a second join record arrived before the first load finished): keep the
        // first backup, which holds the user's real slot.
        if (s_slotBorrowed)
        {
            enhanced::Log("coop: sync: save slot %d is still borrowed; keeping the first backup", slot + 1);
            return;
        }
        s_slotBackup.resize(2 * kRecordSize);
        std::memcpy(s_slotBackup.data(), save->mRecords[slot], kRecordSize);
        std::memcpy(s_slotBackup.data() + kRecordSize, save->mMirror[slot], kRecordSize);
        s_slotBackupIndex = ::game::save::sSaveManager::m_instance->mSlot;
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
        std::memcpy(save->mRecords[slot], s_slotBackup.data(), kRecordSize);
        std::memcpy(save->mMirror[slot], s_slotBackup.data() + kRecordSize, kRecordSize);
        ::game::save::sSaveManager::m_instance->mSlot = s_slotBackupIndex;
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
    // the loader moves the puppet itself (Unpark, entryChara), and a bot warp doesn't move it either:
    // the puppet's node stayed in the list of the room it was in before (tr21 after Join-Fast2 and a
    // warp into tr1e). A resync or mid-game join then loaded the host's record with no Billy (the
    // guest's controlled unit stayed Rebecca, partner NULL), and a zombie forced onto Billy read
    // NULL+0x44 (0x421D27). So before every capture each player's node goes into the list of the
    // room its unit is in. A unit the loader hides (parked or spectating) is left as it is, except
    // the puppet parked because the other player is in another room (RemotePlayerElsewhere): the
    // host's game had moved its unit along with the local player, so the capture stored the local
    // room for it too and a resync loaded the guest as Rebecca with no Billy (15 Dec 2026). Its
    // node goes into the list of the room that player is in, and with `elsewhere` set the caller
    // gives the captured node that player's place (PlacePartner). Returns true then.
    // `known`: that place given by the caller (the other player's last one, its session over: the hand-back's reload).
    bool FixPlayerNodes(const char* why, enhanced::coop::RemotePlace* elsewhere = nullptr, const enhanced::coop::RemotePlace* known = nullptr)
    {
        auto players = ::game::chara::sPlayer::m_instance;
        auto view = View();
        if (players == nullptr || view == nullptr || !view->Valid())
            return false;
        bool apart = false;
        for (bool controlled : {true, false})
        {
            auto unit = controlled ? players->mpControlled : players->mpPartner;
            if (unit == nullptr)
                continue;
            auto scene = unit->mpScene;
            int32_t slot = unit->mArrangeSlot;
            int32_t room = scene != nullptr ? static_cast<int32_t>(scene->mBaseRoom) : -1;
            if (enhanced::coop::PlayerUnitParked(unit))
            {
                if (controlled || elsewhere == nullptr || slot < 0 || slot >= sync::kRecordNodes)
                    continue;
                if (known != nullptr)
                    *elsewhere = *known;
                else if (!enhanced::coop::RemotePlayerElsewhere(*elsewhere) && !enhanced::coop::RemotePlayerLastPlace(*elsewhere))
                    continue;
                room = elsewhere->listRoom;
                apart = true;
            }
            if (slot < 0 || slot >= sync::kArrangeNodes || room < 0 || room >= sync::kRoomCount)
                continue;
            int32_t from = view->NodeRoom(static_cast<uint16_t>(slot));
            // A freed player node (room -1: a room applied by an older build freed it) is taken back too.
            sync::FreeList free = GameFreeList();
            if (view->MoveToRoom(static_cast<uint16_t>(slot), static_cast<uint16_t>(room), &free))
            {
                enhanced::Log("coop: sync: %s: %s's arrange node %d moved from room list %d to %d, the room it is in (%s)", why,
                             IsBilly(unit) ? "Billy" : "Rebecca", slot, from, room, controlled ? "controlled" : "partner");
            }
        }
        return apart;
    }

    // The captured record's partner at the other player's place (FixPlayerNodes put its node into
    // that room's list already).
    void PlacePartner(uint8_t* record, const enhanced::coop::RemotePlace& p, const char* why)
    {
        bool ok = sync::PlaceRecordPartner(record, kRecordSize, p.listRoom, p.pos, p.yaw);
        char room[16];
        enhanced::FormatRoomCode(p.room, room);
        enhanced::Log("coop: sync: %s: the partner (parked here) %s in the record where the other player is: %s, list %d, at (%.1f, %.1f, %.1f) "
                     "in the room, yaw %.2f",
                     why, ok ? "placed" : "NOT placed", room, p.listRoom, p.pos[0], p.pos[1], p.pos[2], p.yaw);
    }

    // The partner's state that the network gives the puppet, put right for a record: a capture for the other player
    // (CaptureRecord) and, Test session fixes (16 Dec 2026), the game's own save in a session (Hook_StoreGameData),
    // the guest's typewriter save included.
    void PreparePartnerForRecord(const char* why)
    {
        // The puppet partner wears the remote player's weapon (M1 copies it with equipWeapon), which
        // before the join comes from the guest's own save and needn't be in that character's bag
        // here. A record with such a partner crashed the guest's load at 0x5120B2 (room init ->
        // re-equip 0x4DB430 -> equipWeapon). So the partner gets its bag's weapon for the capture.
        if (auto players = ::game::chara::sPlayer::m_instance)
            if (auto partner = players->mpPartner)
                if (auto items = ::game::chara::sItem::m_instance)
                {
                    int c = IsBilly(partner) ? 1 : 0;
                    const auto& bag = items->mBags[c];
                    int32_t equipped = bag.mEquipped;
                    int32_t weapon = 0;
                    if (equipped >= 0 && equipped < 6)
                        weapon = items->ItemtoWeapon(bag.mCharId, bag.mSlots[equipped].mId);
                    if (weapon < 0)
                        weapon = 0;
                    uint32_t worn = partner->mWeapon;
                    if (worn != static_cast<uint32_t>(weapon))
                    {
                        partner->equipWeapon(static_cast<uint32_t>(weapon));
                        enhanced::coop::PuppetWeaponReset();
                        enhanced::Log("coop: sync: %s: partner weapon %u -> %d (its bag's) for the record", why, worn, weapon);
                    }
                }
        // The puppet is not solid while the network drives it (+0x16EC bit 0x1, which the player's
        // record keeps): clear it for the capture; the next driven frame sets it again.
        if (auto players = ::game::chara::sPlayer::m_instance)
            if (auto partner = players->mpPartner)
            {
                if (partner->mCollision & 1)
                {
                    partner->offCommonFlag(1);
                    enhanced::Log("coop: sync: %s: puppet made solid again for the record", why);
                }
                // The damage and grab bits 0x100 / 0x200 and the status 0x100 go into the record too (record
                // +0x10 0x100 / 0x800 / 0x200, 0x512EC0): the puppet's come from the remote player's state
                // (puppet_held.h), not from a damage state of its own, and would load as a character no
                // zombie attacks. The next driven frame sets the bits again if the remote player is held.
                if (enhanced::coop::PuppetDriven())
                {
                    uint32_t bits = partner->mCollision & kCollisionHeld;
                    uint32_t status = partner->mStatus & kStatusHeld;
                    if (bits != 0)
                        partner->offCommonFlag(kCollisionHeld);
                    if (status != 0)
                        partner->offPlayerFlag(kStatusHeld);
                    if (bits != 0 || status != 0)
                        enhanced::Log("coop: sync: %s: the puppet's damage bits 0x%X and status 0x%X cleared for the record", why,
                                     bits, status);
                }
            }
    }

    // Host: the game as a save record (0x6136D0 into the spare slot, which is put back at once). `known`: the parked
    // partner's place (see FixPlayerNodes); `forSelf`: the record is for this game (the hand-back's reload), not swapped.
    uint64_t s_testCaptureBusyMs; // bot CoopTest 49: the capture counts as busy until then
    bool CaptureRecord(std::vector<uint8_t>& record, const enhanced::coop::RemotePlace* known = nullptr, bool forSelf = false)
    {
        auto save = SaveObject();
        if (save == nullptr || save->mOp != 0 || save->mStep != 0 || NowMs64() < s_testCaptureBusyMs)
            return false;
        PreparePartnerForRecord("capture");
        int slot = Opt().spareSlot;
        // cSaveManager outside the 20 records and the 20 mirrors (header, the gap between them, the
        // tail): a capture into the borrowed slot must leave it as it was. Checked on every capture.
        struct Range
        {
            size_t at, size;
        };
        constexpr size_t kRecords = offsetof(::game::save::cSaveManager, mRecords), kMirror = offsetof(::game::save::cSaveManager, mMirror);
        constexpr Range kOutside[] = {{0x00, kRecords}, {kRecords + 20 * kRecordSize, kMirror - (kRecords + 20 * kRecordSize)},
                                      {kMirror + 20 * kRecordSize, sizeof(::game::save::cSaveManager) - (kMirror + 20 * kRecordSize)}};
        std::vector<uint8_t> before;
        const auto* bytes = reinterpret_cast<const uint8_t*>(save);
        for (const auto& r : kOutside)
            before.insert(before.end(), bytes + r.at, bytes + r.at + r.size);
        enhanced::coop::RemotePlace elsewhere;
        bool apart = FixPlayerNodes("capture", &elsewhere, known);
        // A spectator's own character is kept below the floor: the capture stores the units' positions,
        // and a guest loaded it there (sh2a: Rebecca fell from y -99000 with her AI on). Captured at its
        // place instead (for the Centurion's cage the place the game put her, coop.cpp).
        bool lifted = enhanced::coop::SpectatorParkForCapture(true);
        BorrowSlot(save, slot);
        s_applyingRemote = true;
        enhanced::ItemBoxKeepSlotRecords(true); // the borrowed slot's box record isn't the capture's
        save->storeGameData(slot);
        enhanced::ItemBoxKeepSlotRecords(false);
        s_applyingRemote = false;
        if (lifted)
        {
            enhanced::coop::SpectatorParkForCapture(false);
            enhanced::Log("coop: sync: capture: this player's own (spectating, parked) character captured at its place, not below the floor");
        }
        record.assign(save->mMirror[slot], save->mMirror[slot] + kRecordSize);
        RestoreSlot();
        if (apart)
            PlacePartner(record.data(), elsewhere, "capture");
        // The record is for the other player: with the characters in different rooms it loads that
        // player's character's room, controlling it (0x60EC90). Not while either player spectates
        // (the spectator's controlled unit is the other character, in the same room).
        {
            sync::RecordPlayers was;
            sync::ReadRecordPlayers(record.data(), record.size(), was);
            if (!forSelf && !enhanced::coop::StorySpectating() && !enhanced::coop::RemotePlayerSpectating() &&
                sync::SwapRecordPlayers(record.data(), record.size()))
                enhanced::Log("coop: sync: capture: the characters are in different rooms (lists %d and %d): the record's players swapped, "
                             "so the other player loads its own character's room (node %d)",
                             was.controlledRoom, was.partnerRoom, was.partnerSlot);
        }
        {
            sync::RecordPlayers rp;
            if (sync::ReadRecordPlayers(record.data(), record.size(), rp))
            {
                float at[2][3] = {};
                int32_t slots[2] = {rp.controlledSlot, rp.partnerSlot};
                for (int k = 0; k < 2; k++)
                    if (slots[k] >= 0 && slots[k] < sync::kRecordNodes)
                        std::memcpy(at[k], record.data() + sync::kRecordArrange + static_cast<size_t>(slots[k]) * sync::kNodeSize + sync::kRecordNodePos,
                                    sizeof(at[k]));
                enhanced::Log("coop: sync: capture: players in the record: controlled node %d at (%.0f, %.0f), partner node %d at (%.0f, %.0f)",
                             rp.controlledSlot, at[0][0], at[0][2], rp.partnerSlot, at[1][0], at[1][2]);
            }
        }
        {
            char diffs[160] = "";
            size_t n = 0, k = 0;
            int count = 0;
            for (const auto& r : kOutside)
                for (size_t i = 0; i < r.size; i++, k++)
                    if (bytes[r.at + i] != before[k])
                    {
                        if (count++ < 8 && n + 24 < sizeof(diffs))
                            n += std::snprintf(diffs + n, sizeof(diffs) - n, " +0x%X:%02X>%02X", static_cast<unsigned>(r.at + i), before[k],
                                               bytes[r.at + i]);
                    }
            enhanced::Log("coop: sync: capture: %d byte(s) of cSaveManager outside the records changed%s", count, diffs);
        }
        return true;
    }

    // Guest: loads a record the way the title screen does (aInGameStart mode 1 -> applyGameData).
    bool LoadRecord(const std::vector<uint8_t>& record)
    {
        auto save = SaveObject();
        auto gameState = ::game::game_info::sGameInfo::m_instance;
        auto area = ::mt::sArea::mpInstance;
        if (save == nullptr || gameState == nullptr || area == nullptr || record.size() != kRecordSize || save->mOp != 0 ||
            save->mStep != 0)
            return false;
        int slot = Opt().spareSlot;
        BorrowSlot(save, slot);
        std::memcpy(save->mMirror[slot], record.data(), kRecordSize);
        ::game::save::sSaveManager::m_instance->mSlot = slot;
        // As the title's Load Game: its load op applies the slot right after the disk read
        // (0x6127D0); then 0x5ECAFA restores the +0x60 flag and starts mode 1 (0x405460 applies
        // the slot sSaveManager+0x24 again and starts its room).
        s_guestLoadPending = true;
        s_loadSawOtherArea = false;
        s_nextGameFromRecord = true;
        save->applyGameData(slot);
        gameState->setWeskerMode(record[8] != 0);
        gameState->setGameStartMode(1);
        area->jump(&::game::area::aInGameStart::DTI);
        return true;
    }

    // ---- Test session fixes (16 Dec 2026): the hand-back with the players apart ------------------------------
    // The other player's session ended (it left, crashed or timed out) while it was in another room. Its character
    // (the puppet) was then hidden below the floor in this player's room (OnRoomTransitionDone moves it along, so
    // the room it really is in can be torn down), and the AI's hand-back put it next to this player: the old host's
    // character "teleported" into the old guest's room. The vanilla game keeps a partner that stayed behind in its
    // own room. So this game reloads itself from a capture with the partner at the other player's last place (the
    // resync-apart record: FixPlayerNodes + PlacePartner, not swapped), through the title like the guest's hard
    // resync (a load from inside the game asserts), its start caption closed at once (SyncReloadWithPartnerAt).
    enum class SelfReload
    {
        Idle,
        ToTitle, // jumped to the title; the record loads once the title can take it
        Loading, // LoadRecord ran; done at the first room frame after the load
    };
    SelfReload s_self = SelfReload::Idle;
    uint64_t s_selfWaitLogMs; // the last "the reload waits at the title" line
    uint64_t s_testReloadHoldMs; // bot CoopTest 25: the reload's title counts as busy until then
    const char* s_goTitleWhy; // SyncGoToTitle waits for the save manager
    std::vector<uint8_t> s_selfRecord;
    uint64_t s_selfStartMs;
    bool s_selfBusyLogged;
    bool s_selfRoomStarting; // the loaded room's start was seen (RoomStartState below 2)
    bool s_selfCaptionClose; // the reloaded room's start caption is closed once it shows (SelfReloadTick)
    // Guest: the host's New Game, started the way the title's New Game does (0x5ED170 after the Game
    // Setup screen): the difficulty (title state 0x22 writes sGameInfo +0x34), 0x59D530(false),
    // setGameStartMode(0), jump(aInGameStart). aInGameStart's mode 0 (0x4057A0) then sets up the new game
    // and the opening plays.
    bool StartFollowedNewGame(uint8_t difficulty)
    {
        auto gameState = ::game::game_info::sGameInfo::m_instance;
        auto area = ::mt::sArea::mpInstance;
        if (gameState == nullptr || area == nullptr)
            return false;
        gameState->mDifficulty = difficulty;
        gameState->setWeskerMode(false);
        gameState->setGameStartMode(0);
        area->jump(&::game::area::aInGameStart::DTI);
        return true;
    }

    // --- Apply ----------------------------------------------------------------------------------

    // An enemy flag set in this room spawns its records the way the script's SetEnemyFlag (op
    // 0x27, 0x577970) does: through 0x59C320, which first loads the chara resources the records
    // need (0x59C680 asks; sFlagManager +0x13C is its state) and returns 1 only once it has set the flag
    // and spawned them, so it runs again on later frames. sFlagManager::set (0x59BD50) spawns at once: sh1d
    // T15 sets enemy flag 111 right after Demo 51, and the guest's Centurion came without its
    // model or motions (motion 0xFFFF, child scene null) and stayed invisible.
    bool IsEnemyFlag(uint16_t id) { return id >= 0x312 && id < 0x412; }

    void PumpSpawns()
    {
        auto flags = ::game::flag::sFlagManager::m_instance;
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
            flags->setWithoutCheck(p.id, p.value);
            enhanced::Log("coop: sync: enemy flag 0x%03X=%u: %s; set raw", p.id, p.value,
                         LocalRoom() != p.room ? "this player left the room before its resources loaded" : "its resources didn't load in 30 s");
            s_pendingSpawns.erase(s_pendingSpawns.begin());
            return;
        }
        if (!s_spawnOwnsLoad && flags->mLoadState != 0)
            return; // a script's SetEnemyFlag is loading: ours goes after it
        bool done = flags->setEnemyAsync(p.id, p.value) != 0;
        s_spawnOwnsLoad = !done && flags->mLoadState != 0;
        if (done)
        {
            enhanced::Log("coop: sync: enemy flag 0x%03X=%u set after loading its resources (%llu ms)", p.id, p.value,
                         static_cast<unsigned long long>(now - p.startMs));
            s_pendingSpawns.erase(s_pendingSpawns.begin());
        }
    }

    void ApplyFlags(const sync::FlagApply& f)
    {
        auto flags = ::game::flag::sFlagManager::m_instance;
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
                flags->setWithoutCheck(op.id, op.value);
            else if (IsEnemyFlag(op.id) && op.value != 0)
            {
                bool idle = s_pendingSpawns.empty() && flags->mLoadState == 0;
                bool done = idle && flags->setEnemyAsync(op.id, op.value) != 0;
                if (idle)
                    s_spawnOwnsLoad = !done && flags->mLoadState != 0;
                if (!done)
                {
                    s_pendingSpawns.push_back({op.id, op.value, LocalRoom(), NowMs64()});
                    enhanced::Log("coop: sync: enemy flag 0x%03X=%u waits for its resources to load", op.id, op.value);
                }
            }
            else
                flags->set(op.id, op.value);
            s_flagOpsApplied++;
            enhanced::coop::StoryRemoteBgChangeFlag(op.id);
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
            if (auto sound = ::game::sound::sBH0Sound::mpInstance)
                sound->BgmPlay();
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

    int32_t CountIn(const ::game::chara::cBaggage::Slot* slots, int32_t item);

    void WriteBag(const sync::BagWrite& w)
    {
        auto items = ::game::chara::sItem::m_instance;
        if (items == nullptr || w.character > 1)
            return;
        auto& bag = items->mBags[w.character];
        bool own = s_session != nullptr && s_session->Bags().Owns(w.character);
        int32_t equipped = bag.mEquipped;
        bool guarded = s_pickupGuard.Armed() && own;
        int32_t before = guarded ? CountIn(bag.mSlots, s_pickupGuard.Item()) : 0;
        std::memcpy(&bag, w.bag.bytes.data(), sizeof(bag));
        if (guarded)
            s_pickupGuard.OnBagTransfer(CountIn(bag.mSlots, s_pickupGuard.Item()) - before);
        items->mToggle[w.character] = static_cast<uint8_t>(w.bag.Word(16));
        if (own && equipped >= 0 && bag.mEquipped == -1 && !enhanced::coop::StorySpectating())
            if (auto players = ::game::chara::sPlayer::m_instance; players != nullptr && players->mpControlled != nullptr)
                players->mpControlled->equipWeapon(0);
        s_bagWrites++;
        LogBag("wrote", w.character, w.bag);
    }

    void ApplyBag(const sync::BagWrite& w)
    {
        auto items = ::game::chara::sItem::m_instance;
        auto flags = ::game::flag::sFlagManager::m_instance;
        if (items == nullptr || w.character > 1)
            return;
        bool loading = flags != nullptr && flags->mLoadState != 0;
        auto now = sync::BagData::From(reinterpret_cast<const uint8_t*>(&items->mBags[w.character]), items->mToggle[w.character]);
        if (s_heldBags[w.character] || (loading && w.bag.Word(15) != now.Word(15)))
        {
            if (!s_heldBags[w.character])
                enhanced::Log("coop: sync: %s's bag waits: a spawn is loading resources for the weapon equipped now (%d, the write has %d)",
                              w.character == 0 ? "Rebecca" : "Billy", static_cast<int>(now.Word(15)), static_cast<int>(w.bag.Word(15)));
            s_heldBags[w.character] = w;
            FlushHeldBags(false);
            return;
        }
        WriteBag(w);
    }

    bool ReturnBagItem(const BagReturn& refund)
    {
        auto items = ::game::chara::sItem::m_instance;
        if (items == nullptr)
            return false;
        const auto& it = refund.item;
        auto& bag = items->mBags[refund.character];
        int slot = bag.GetItem(it.id, it.count);
        if (slot >= 0)
        {
            if (s_pickupGuard.Armed() && s_pickupGuard.Item() == it.id)
                s_pickupGuard.OnBagTransfer(it.count > 0 ? it.count : 1);
            enhanced::Log("coop: sync: bag proposal %u undone: item %d x%d returned in slot %d", refund.proposal, it.id, it.count, slot);
            return true;
        }
        auto players = ::game::chara::sPlayer::m_instance;
        auto local = players != nullptr ? players->mpControlled : nullptr;
        auto put = ::game::chara::sItemPut::m_instance;
        if (local == nullptr || put == nullptr || local->mpScene == nullptr)
            return false;
        int32_t item[2] = {it.id, it.count};
        float pos[3] = {local->mPos[0], local->mPos[1], local->mPos[2]};
        float rot[3] = {0, 0, 0};
        if (enhanced::coop::Hook_CreateItem(put, nullptr, item, pos, rot) == nullptr)
            return false;
        enhanced::Log("coop: sync: bag proposal %u undone: item %d x%d returned on the floor at %.0f %.0f %.0f",
                     refund.proposal, it.id, it.count, pos[0], pos[1], pos[2]);
        return true;
    }

    // Use the game's bag and floor writers so the next diff sends the refund as an owner change.
    void UndoBag(const sync::BagUndo& u)
    {
        if (u.character <= 1 && s_heldBags[u.character])
            FlushHeldBags(true); // the undo edits the game's bag: the write before it goes first
        auto items = ::game::chara::sItem::m_instance;
        if (items == nullptr || u.character > 1)
            return;
        const char* who = u.character == 0 ? "Rebecca" : "Billy";
        auto& bag = items->mBags[u.character];
        for (const auto& it : u.remove)
        {
            int r = bag.SubItem(it.id, it.count);
            enhanced::Log("coop: sync: bag proposal %u undone: item %d x%d taken back out of %s's bag (slot %d)", u.proposal,
                         it.id, it.count, who, r);
        }
        for (const auto& it : u.add)
        {
            BagReturn refund{u.character, u.proposal, it};
            if (!ReturnBagItem(refund))
            {
                s_bagReturns.push_back(refund);
                enhanced::Log("coop: sync: bag proposal %u: keeping item %d x%d until it can be returned", u.proposal, it.id, it.count);
            }
        }
    }

    // In a loaded room a node written from the peer gets its unit now, the way room entry does (0x4109F0).
    void* SpawnIfLoaded(uint16_t room, uint16_t slot)
    {
        auto scene = LoadedScene(room);
        if (scene == nullptr || FindItemUnit(room, slot) != nullptr)
            return nullptr;
        s_applyingRemote = true;
        auto unit = ::game::arrange::sArrange::m_instance->loadCharRaw(scene, slot, ::game::arrange::sArrange::sSpawnFlags);
        // loadCharRaw leaves the unit with no scene (room entry puts its units in later): without one, the peer's
        // later pickup didn't find it (the bottle stayed on this floor) and it belonged to no room.
        if (unit != nullptr && unit->mpScene == nullptr)
            if (auto si = ::game::scene::sSceneInfo::m_instance)
                si->entryChara(scene, unit);
        s_applyingRemote = false;
        // Records are scene-relative (saveRoomOnExit subtracts the scene's origin); the unit is in world space.
        if (unit != nullptr)
            for (int i = 0; i < 3; i++)
                unit->mPos[i] += scene->mOrigin[i];
        return unit;
    }

    // This player's own bag: its count of `item` (PickupGuard).
    ::game::chara::cBaggage* OwnBag()
    {
        auto items = ::game::chara::sItem::m_instance;
        return items != nullptr ? &items->mBags[Opt().character == enhanced::coop::PlayerCharacter::Billy ? 1 : 0] : nullptr;
    }
    int32_t CountIn(const ::game::chara::cBaggage::Slot* slots, int32_t item)
    {
        int32_t n = 0;
        for (int i = 0; i < 7; i++)
            if (slots[i].mId == item)
                n += slots[i].mAmount > 0 ? slots[i].mAmount : 1;
        return n;
    }
    int32_t OwnItemCount(int32_t item)
    {
        auto bag = OwnBag();
        return bag != nullptr ? CountIn(bag->mSlots, item) : 0;
    }

    // The other player's pickup takes `unit` off this floor while this player's take screen may still offer it: its
    // confirm puts the item into this bag too, and its pickup event never comes (the unit is gone). PickupGuard.
    // In phase 5 only a take screen of this very unit counts: the inventory is phase 5 too, and its Exchange can bring
    // the same item into this bag (16 Dec 2026 session: Billy's freshly picked-up Microfilm A, item 99, came to
    // Rebecca by Exchange and was taken back out as a late take: lost). Phase 2 (a message or a choice, no Exchange
    // there) keeps the old rule: next to it (within 150 units). The bag's count before the screen opened is the last
    // normal-play frame's (the confirm sends the bag ~1.5 s before the pickup event).
    void ArmPickupGuard(const ::game::chara::uItem* unit, int32_t item, int32_t amount)
    {
        auto rc = ::game::room::sRoomControl::m_instance;
        auto menu = ::game::gui::sSubMenu::m_instance;
        auto gui = menu != nullptr ? menu->mpGUI : nullptr;
        auto players = ::game::chara::sPlayer::m_instance;
        auto local = players != nullptr ? players->mpControlled : nullptr;
        int phase = rc != nullptr ? rc->mPhases.mPhase : -1;
        bool prompt = phase == kPhaseSubScreen && gui != nullptr && gui->mpPickupItem == unit;
        bool nearby = false;
        if (phase == kPhaseMessage && local != nullptr)
        {
            float dx = local->mPos[0] - unit->mPos[0], dz = local->mPos[2] - unit->mPos[2];
            nearby = dx * dx + dz * dz <= 150.0f * 150.0f;
        }
        if (!prompt && !nearby)
            return;
        s_pickupGuard.Arm(item, amount, CountIn(s_playBag, item), NowMs64());
        enhanced::Log("coop: sync: the other player took item %d x%d while %s: a late take of it here goes back out", item, amount,
                     prompt ? "our take screen offered it" : "our message was open next to it");
    }

    // A node op names the room the player stands in, which can be a variant (tr1e = 30); the game keeps the node in
    // its base room's arrange list (tr06 = 6), as the room field of the node's bytes says. Linked into the variant's
    // list, the peer's drop made the room hashes differ after every drop in tr1e / tr1f / tr21 (a resync each) and the
    // game never spawned the item from that list after a reload. ListRoomOf: ArrangeView::SetListRoom.
    uint16_t NodeListRoom(const sync::NodeOp& op)
    {
        int32_t r = sync::LoadI32(op.node.bytes.data() + sync::kNodeRoom);
        return r >= 0 && r < sync::kRoomCount ? static_cast<uint16_t>(r) : ListRoomOf(op.room);
    }
    // The list a node at `slot` of the op's room is in here: the room's own, or its base room's.
    uint16_t SlotListRoom(const sync::ArrangeView& view, uint16_t room, uint16_t slot)
    {
        return view.InRoom(slot, room) ? static_cast<uint16_t>(view.NodeRoom(slot)) : room;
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
                ArmPickupGuard(unit, op.item, op.amount);
                s_applyingRemote = true;
                ::game::chara::sItemPut::m_instance->DeleteItem(unit);
                s_applyingRemote = false;
                enhanced::Log("coop: sync: remote pickup %s slot %u (item %d x%d): item taken off the floor here", code, op.slot,
                             op.item, op.amount);
            }
            else
            {
                // Diagnostics: the item units this PC has (the unit of a written node wasn't found).
                static uint32_t s_missLogs;
                if (s_missLogs++ < 6)
                    if (auto gc = ::game::chara::sGameChara::m_instance)
                    {
                        char list[240];
                        size_t n = 0;
                        list[0] = '\0';
                        for (const auto& e : gc->mUnits)
                        {
                            auto u = e.mpUnit;
                            if (u == nullptr || n + 32 >= sizeof(list))
                                continue;
                            uintptr_t vt = ReadAt<uintptr_t>(u, 0);
                            if (vt != ::game::chara::uItem::kVtable && u->mArrangeSlot != op.slot)
                                continue;
                            n += std::snprintf(list + n, sizeof(list) - n, " %d/%d/%d%s", u->mArrangeSlot, u->mpScene != nullptr ? u->mpScene->mRoom : -1,
                                               u->mpScene != nullptr ? u->mpScene->mBaseRoom : -1, vt == ::game::chara::uItem::kVtable ? "" : "(not uItem)");
                        }
                        enhanced::Log("coop: sync: remote pickup: no unit for slot %u; item units (slot/room/base):%s", op.slot, list);
                    }
                view->RemovePickup(SlotListRoom(*view, op.room, op.slot), op.slot, free);
                enhanced::Log("coop: sync: remote pickup %s slot %u (item %d x%d): node updated", code, op.slot, op.item, op.amount);
            }
            break;
        case sync::NodeOpKind::WriteNode:
        {
            view->WriteNode(NodeListRoom(op), op.slot, op.node, free);
            void* unit = SpawnIfLoaded(op.room, op.slot);
            enhanced::Log("coop: sync: node %s slot %u written (item %d x%d)%s", code, op.slot, op.item, op.amount,
                         unit != nullptr ? ", unit spawned in the loaded room" : "");
            break;
        }
        case sync::NodeOpKind::FreeNode:
            if (auto unit = FindItemUnit(op.room, op.slot))
            {
                s_applyingRemote = true;
                ::game::chara::sItemPut::m_instance->DeleteItem(unit);
                s_applyingRemote = false;
            }
            else
                view->FreeNode(SlotListRoom(*view, op.room, op.slot), op.slot, free);
            enhanced::Log("coop: sync: node %s slot %u freed", code, op.slot);
            break;
        case sync::NodeOpKind::AllocateForPeer:
        {
            int slot = ::game::arrange::sArrange::m_instance->createUID(NodeListRoom(op));
            if (slot < 0)
            {
                enhanced::Log("coop: sync: no free node for the peer's drop in %s", code);
                break;
            }
            view->WriteNode(NodeListRoom(op), static_cast<uint16_t>(slot), op.node, free);
            SpawnIfLoaded(op.room, static_cast<uint16_t>(slot));
            s_session->LocalEvent(out, [&](sync::RoomSync& r, sync::Outbox& o)
                                  { r.ConfirmPeerDrop(op.room, static_cast<uint16_t>(slot), op.fromSlot, op.node, o); });
            enhanced::Log("coop: sync: peer drop in %s: slot %u (peer's %u)", code, slot, op.fromSlot);
            break;
        }
        case sync::NodeOpKind::MoveNode:
            view->WriteNode(NodeListRoom(op), op.slot, op.node, free);
            if (op.freeFrom)
                view->FreeNode(SlotListRoom(*view, op.room, op.fromSlot), op.fromSlot, free);
            if (auto unit = FindItemUnit(op.room, op.fromSlot))
                unit->mArrangeSlot = op.slot;
            enhanced::Log("coop: sync: our drop in %s moved from slot %u to %u", code, op.fromSlot, op.slot);
            break;
        case sync::NodeOpKind::UndoPickup:
        {
            auto items = ::game::chara::sItem::m_instance;
            uint8_t c = Opt().character == enhanced::coop::PlayerCharacter::Billy ? 1 : 0;
            if (items != nullptr)
            {
                s_applyingRemote = true;
                int r = items->mBags[c].SubItem(op.item, op.amount);
                s_applyingRemote = false;
                s_ownBagEdited = true;
                enhanced::Log("coop: sync: pickup of item %d x%d in %s refused by the owner: removed from the bag (%d)", op.item,
                             op.amount, code, r);
            }
            break;
        }
        case sync::NodeOpKind::PickupSent:
            enhanced::Log("coop: sync: our pickup of our drop in %s (item %d x%d) sent for slot %u (ours was %u)", code, op.item,
                         op.amount, op.slot, op.fromSlot);
            break;
        case sync::NodeOpKind::ClaimKept:
            enhanced::Log("coop: sync: the other player's pickup of item %d x%d at %s slot %u: not on our floor and not taken "
                         "here; left to them", op.item, op.amount, code, op.slot);
            break;
        case sync::NodeOpKind::ClaimRepeated:
            enhanced::Log("coop: sync: the other player's pickup of item %d x%d at %s slot %u came again: nothing to do", op.item,
                         op.amount, code, op.slot);
            break;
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
                        ::game::chara::sItemPut::m_instance->DeleteItem(unit);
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
            char list[320];
            size_t n = 0;
            list[0] = '\0';
            for (const auto& e : r.nodes)
            {
                // The first byte whose hashed form differs (the one behind the mismatch), else the first raw one with a '~'.
                const uint8_t* local = view->NodePtr(e.slot);
                uint8_t hl[sync::kNodeSize], hr[sync::kNodeSize];
                sync::HashedNode(local, hl);
                sync::HashedNode(e.node.bytes.data(), hr);
                size_t at = sync::kNodeSize;
                for (size_t o = 4; o < sync::kNodeSize && at == sync::kNodeSize; o++)
                    if (hl[o] != hr[o])
                        at = o;
                bool hashed = at < sync::kNodeSize;
                for (size_t o = 4; o < sync::kNodeSize && at == sync::kNodeSize; o++)
                    if (local[o] != e.node.bytes[o])
                        at = o;
                if (at < sync::kNodeSize && n + 24 < sizeof(list))
                    n += std::snprintf(list + n, sizeof(list) - n, " %s%u+%02zX:%02X>%02X", hashed ? "" : "~", e.slot, at, local[at],
                                       e.node.bytes[at]);
            }
            enhanced::Log("coop: sync: room %s resync: %zu nodes here, %zu from the peer; first differing hashed byte per node (~: raw only):%s",
                         code, view->Slots(r.room).size(), r.nodes.size(), list);
        }
        view->ApplyRoom(r, GameFreeList());
        s_roomsApplied++;
        enhanced::Log("coop: sync: room %s applied (%zu nodes, reason %u)", code, r.nodes.size(), static_cast<unsigned>(r.reason));
    }

    // Stores the live units of every loaded scene into sArrange (what a save does first).
    void StoreLiveRooms()
    {
        if (auto si = ::game::scene::sSceneInfo::m_instance)
            si->saveLocateAll(1);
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

    // Open items day (16 Dec 2026): after a save record for the guest, the rooms whose fixed objects this game has
    // stored (ArrangeView::RoomsWithStoredFixed): the record doesn't carry them, and each was one room resync after the
    // join (tr08's 1004-1006, +0x49 00>01). They wait in the guest's inbox behind the record.
    void SendStoredFixedRooms(sync::Outbox& out)
    {
        auto view = View();
        if (view == nullptr)
            return;
        char list[160] = "";
        size_t n = 0;
        for (auto room : view->RoomsWithStoredFixed())
        {
            s_session->SendRoomSnapshot(room, out, sync::RoomNodesReason::Resync);
            char code[16];
            enhanced::FormatRoomCode(room, code);
            if (n + 20 < sizeof(list))
                n += static_cast<size_t>(std::snprintf(list + n, sizeof(list) - n, "%s%s", n > 0 ? ", " : "", code));
        }
        if (n > 0)
            enhanced::Log("coop: sync: rooms with stored fixed objects sent after the record: %s", list);
    }

    // The other PC's SyncRestart (sync_session.h): the counts start again from it.
    void LogPeerRestart()
    {
        if (s_apply.peerRestart == 1)
            enhanced::Log("coop: sync: the other PC's session started anew: its counts and the flags' seq start again here (answered)");
        else if (s_apply.peerRestart == 2)
            enhanced::Log("coop: sync: the other PC answered our session's restart: the counts start again both ways");
    }

    // Applies s_apply. Returns false when a save record must be loaded first.
    // Host: the guest asked for our game (its title, a resync): capture it and send it. False when the save manager is busy.
    bool SendAskedRecord(sync::Outbox& out)
    {
        std::vector<uint8_t> record;
        if (!CaptureRecord(record))
            return false;
        // #176: the guest loads this record from its title: both games freeze until it has.
        // JoinHold goes out now, ahead of the record (queued in `out`, sent after this).
        enhanced::coop::JoinHostBegin();
        enhanced::coop::StorySendRunsInProgress();
        s_session->SendSave(record.data(), record.size(), out);
        SendStoredFixedRooms(out);
        enhanced::Log("coop: sync: save record captured and sent (%zu bytes) for a hard resync", record.size());
        return true;
    }

    void ApplyAll(sync::Outbox& out)
    {
        // Bags before flags: a spawn started by a flag of this batch loads for the bag that came with it
        // (s_heldBags: a write during a load waits).
        for (const auto& b : s_apply.bags)
            ApplyBag(b);
        ApplyFlags(s_apply.flags);
        for (const auto& r : s_apply.rooms)
            ApplyRoomNodes(r);
        for (const auto& n : s_apply.nodes)
            ApplyNode(n, out);
        if (!s_apply.handoffs.empty())
            SendSnapshotsFor(s_apply.handoffs, out);
        for (const auto& rp : s_apply.rejectedProposals)
        {
            enhanced::Log("coop: sync: our change to %s's bag (proposal %u) was rejected by its owner: %s",
                         rp.proposal.character == 0 ? "Rebecca" : "Billy", rp.proposal.id,
                         rp.outcome == sync::BagOutcome::Undone ? "our half undone" : "nothing of ours to undo");
        }
        for (const auto& u : s_apply.bagUndos)
            UndoBag(u);
        if (!s_apply.bagUndos.empty())
            s_ownBagEdited = true;
        LogPeerRestart();
        if (s_apply.saveRequested && IsHost() && InEnding())
        {
            // A guest back at its title after the ending asks for this game (M14): a record of the ending would put it back
            // into the staff roll. The game is over; the guest stays at its title.
            enhanced::Log("coop: sync: the guest asked for this game during the ending: not sent (the game is over here)");
        }
        else if (s_apply.saveRequested && IsHost() && enhanced::coop::JoinLivePending())
        {
            // Open items day (16 Dec 2026): the guest is loading our record while this game plays on (a live join);
            // its title's ask for our game crossed that record. Before, the join freeze kept it in the inbox until
            // the resume, which drops asks for 3 s; now it came in at once and a second record went out 15 ms
            // after the first (the guest loaded twice).
            enhanced::Log("coop: sync: an ask for our game while the guest loads our record: dropped");
        }
        else if (s_apply.saveRequested && IsHost())
        {
            if (SendAskedRecord(out))
                s_saveAskPendingMs = 0;
            else if (s_saveAskPendingMs == 0)
            {
                s_saveAskPendingMs = NowMs64();
                enhanced::Log("coop: sync: the guest asked for our game; the save manager is busy: the capture is tried again each frame");
            }
        }
        if (s_apply.saveRecord)
            s_pendingRecord = std::move(*s_apply.saveRecord);
        s_apply.Clear();
    }

    // Review S2: an ask the capture failed for (the save manager busy: a save, the save screen) is tried again each frame
    // for kSaveAskRetryMs. Before, the guest at its title asked once and waited for good.
    constexpr uint64_t kSaveAskRetryMs = 10000;
    void RetryAskedRecord(uint64_t now)
    {
        if (s_saveAskPendingMs == 0)
            return;
        const char* drop = !IsHost() ? "not the host" : InEnding() ? "the game is over here (the ending)"
                           : enhanced::coop::JoinLivePending() ? "the guest loads our record already"
                           : now - s_saveAskPendingMs > kSaveAskRetryMs ? "the save manager stayed busy for 10 s" : nullptr;
        if (drop == nullptr && !SendAskedRecord(s_out))
            return;
        if (drop != nullptr)
            enhanced::Log("coop: sync: the guest's ask for our game dropped: %s", drop);
        else
            enhanced::Log("coop: sync: the guest's ask for our game: captured after %llu ms", static_cast<unsigned long long>(now - s_saveAskPendingMs));
        s_saveAskPendingMs = 0;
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
    // Test session fixes (16 Dec 2026): "Loading content" stayed open for good after a join. The title's save
    // steps open a box that only the title's next state closes: state 0x13 (0x5EA940) opens "Loading content"
    // (0x12/4) and starts the read, 0x14 (0x5EBF20) waits out a minimum time (+0x2BC) and then the read
    // (0x613C30), then 0x19 closes the box. A record that came in between (the read done, the timer not) loaded
    // with the save manager idle, the title went, and its box stayed open in the game. 0xF (the DLC check) and
    // 0x17 (creating the file) are the same kind. So the load waits for those states and for the save manager,
    // and a box the title (or the save screen) left open is closed before the area changes.
    bool TitleInSaveStep(int32_t state) { return state == 0xF || state == 0x13 || state == 0x14 || state == 0x17; }
    bool s_saveStepWaitLogged;
    uint64_t s_loadWaitSinceMs; // the host's record waits for the title's save step or a busy save manager (0: not)

    void NoteLoadWait(bool waiting)
    {
        if (!waiting)
            s_loadWaitSinceMs = 0;
        else if (s_loadWaitSinceMs == 0)
            s_loadWaitSinceMs = NowMs64();
    }

    bool SaveManagerBusy()
    {
        auto save = SaveObject();
        return save != nullptr && (save->mOp != 0 || save->mStep != 0);
    }

    bool TitleReadyForLoad()
    {
        if (CurrentArea() != Area::Title)
            return true;
        int32_t state = s_titleObject != nullptr ? s_titleObject->mState : 6;
        if (state >= 6)
        {
            s_loadWaitLogged = false;
            if (TitleInSaveStep(state) || SaveManagerBusy())
            {
                if (!s_saveStepWaitLogged)
                    enhanced::Log("coop: sync: the record load waits for the title's save step (title state 0x%X%s)", state,
                        SaveManagerBusy() ? ", the save manager busy" : "");
                s_saveStepWaitLogged = true;
                NoteLoadWait(true);
                return false;
            }
            NoteLoadWait(false);
            if (s_saveStepWaitLogged)
                enhanced::Log("coop: sync: the title's save step is over (title state 0x%X)", state);
            s_saveStepWaitLogged = false;
            enhanced::coop::CloseLeftoverGameBox("the title screen goes for the loaded game");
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
            auto area = ::mt::sArea::mpInstance;
            if (area == nullptr)
                return;
            NoteLoadWait(SaveManagerBusy());
            if (SaveManagerBusy())
                return; // a save screen reads or writes: the next frame
            enhanced::coop::CloseLeftoverGameBox("this game goes to the title screen for the host's game");
            enhanced::Log("coop: sync: going to the title screen to load the host's save record: %s", why);
            if (s_join == Join::Synced)
                enhanced::coop::EnemyHoldForReload();
            area->jump(&::game::area::aTitle::DTI);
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
            LogPeerRestart();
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
                // Which blocks differed (unconfirmed: a second comparison in a row makes it a resync).
                char what[160] = "";
                size_t n = 0;
                for (const auto& b : s_session->Desync().LastDiff())
                {
                    char room[16] = "";
                    if (b.kind == sync::BlockKind::Room)
                        enhanced::FormatRoomCode(b.room, room);
                    static const char* const kKind[] = {"?", "flags", "bag", "room", "hp", "save"};
                    unsigned k = static_cast<unsigned>(b.kind);
                    if (n < sizeof(what))
                        n += static_cast<size_t>(std::snprintf(what + n, sizeof(what) - n, " %s%s%s", k < 6 ? kKind[k] : "?",
                                                               b.kind == sync::BlockKind::Room ? " " : "", b.kind == sync::BlockKind::Room ? room : ""));
                }
                enhanced::Log("coop: sync: hashes differ (%u -> %u, not confirmed yet):%s", s_seenMismatches, d.mismatches, what);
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
    void __fastcall Hook_DeleteItem(::game::chara::sItemPut* self, void* /*edx*/, ::game::chara::uItem* unit)
    {
        int room = -1, slot = -1, item = 0, amount = 0;
        bool active = !s_applyingRemote && s_session != nullptr && s_join == Join::Synced && unit != nullptr;
        if (active)
            Guarded([&]
            {
                room = ListRoomOfUnit(unit);
                slot = unit->mArrangeSlot;
                if (auto put = unit->mpItem)
                {
                    item = put->mId;
                    amount = put->mAmount;
                }
            });
        self->DeleteItem(unit);
        if (active)
            s_pickupGuard.OnLocalPickup(item, amount);
        if (!active || room < 0 || room >= sync::kRoomCount || slot < 0)
            return;
        char code[16];
        FormatRoomCode(room, code);
        bool sent = true;
        s_session->LocalEvent(s_out, [&](sync::RoomSync& r, sync::Outbox& o)
                              { sent = r.OnLocalPickup(static_cast<uint16_t>(room), static_cast<uint16_t>(slot), item, amount, o); });
        auto rc = ::game::room::sRoomControl::m_instance;
        Log("coop: sync: local pickup %s slot %d (item %d x%d, phase %d)%s", code, slot, item, amount, rc != nullptr ? rc->mPhases.mPhase : -1,
            sent ? "" : ": our drop, sent once the owner has given it its slot");
        Send(s_out);
    }

    ::game::chara::uItem* __fastcall Hook_CreateItem(::game::chara::sItemPut* self, void* /*edx*/, int32_t* item, float* pos, float* rot)
    {
        auto unit = self->CreateItem(item, pos, rot);
        if (s_applyingRemote || s_session == nullptr || s_join != Join::Synced || unit == nullptr)
            return unit;
        Guarded([&]
        {
            int room = ListRoomOfUnit(unit);
            int slot = unit->mArrangeSlot;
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
    // Named for Hook_ReleaseAssertEntry's asm, which only basic asm may reference in a naked function.
    __attribute__((used)) uint32_t s_assertEsi asm("enhanced_coop_assertEsi");
    __attribute__((used)) void __cdecl Hook_ReleaseAssert(const char* file, int line, const char* fmt, ...) asm("enhanced_coop_fatalAssert");
#endif

    void __cdecl Hook_ReleaseAssert(const char* file, int line, const char* fmt, ...)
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
            // Read as a think (fatalAssert's esi is one in cPlayerThink.cpp's asserts): +4 its owner.
            auto obj = reinterpret_cast<::game::chara::cPlayerThink*>(static_cast<uintptr_t>(s_assertEsi));
            auto owner = obj->mpOwner;
            Log("coop:   esi %p (vt %08X, +4 %p: vt %08X think %p scene %p)", static_cast<void*>(obj), ReadAt<uint32_t>(obj, 0),
                static_cast<void*>(owner), owner != nullptr ? ReadAt<uint32_t>(owner, 0) : 0,
                owner != nullptr ? static_cast<void*>(owner->mpThink) : nullptr, owner != nullptr ? static_cast<void*>(owner->mpScene) : nullptr);
        });
        Guarded([&]
        {
            auto players = ::game::chara::sPlayer::m_instance;
            if (players == nullptr)
                return;
            for (bool controlled : {true, false})
            {
                auto unit = controlled ? players->mpControlled : players->mpPartner;
                auto think = unit != nullptr ? unit->mpThink : nullptr;
                auto owner = think != nullptr ? think->mpOwner : nullptr;
                Log("coop:   sPlayer+0x%02X unit %p vt %08X think %p (vt %08X, owner %p, state %d)",
                    static_cast<unsigned>(controlled ? offsetof(::game::chara::sPlayer, mpControlled) : offsetof(::game::chara::sPlayer, mpPartner)),
                    static_cast<void*>(unit), unit != nullptr ? ReadAt<uint32_t>(unit, 0) : 0, static_cast<void*>(think),
                    think != nullptr ? ReadAt<uint32_t>(think, 0) : 0, static_cast<void*>(owner), think != nullptr ? think->mState : -1);
            }
        });
        *static_cast<volatile int*>(nullptr) = 1234;
    }

    // fatalAssert's entry jumps here: keeps ESI, then the logger.
#ifdef _MSC_VER
    __declspec(naked) void Hook_ReleaseAssertEntry()
    {
        __asm {
            mov s_assertEsi, esi
            jmp Hook_ReleaseAssert
        }
    }
#else
    __attribute__((naked)) void Hook_ReleaseAssertEntry()
    {
        asm("movl %esi, enhanced_coop_assertEsi\n\t"
            "jmp enhanced_coop_fatalAssert");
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
        // Also a jump to data (an execute violation: dm00, a call through a float, Dec 2026), where only
        // the stack tells the caller.
        bool execute = e->ExceptionRecord->ExceptionInformation[0] == 8;
        if ((!execute && (eip < 0x401000 || eip >= 0xC50000)) || InterlockedIncrement(&s_logged) > 6)
            return EXCEPTION_CONTINUE_SEARCH;
        char list[400];
        FormatGameStack(reinterpret_cast<const uint32_t*>(e->ContextRecord->Esp), list, sizeof(list));
        Log("coop: CRASH access violation at 0x%08X (%s 0x%08X) eax=%08X ecx=%08X; stack:%s", static_cast<unsigned>(eip),
            execute ? "execute" : e->ExceptionRecord->ExceptionInformation[0] ? "write" : "read",
            static_cast<unsigned>(e->ExceptionRecord->ExceptionInformation[1]), static_cast<unsigned>(e->ContextRecord->Eax),
            static_cast<unsigned>(e->ContextRecord->Ecx), list);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    // Every call of initGameOver (0x5ADCA0) in the game: the player think's deaths (0x4FED6D,
    // 0x5037F1, 0x503A31, 0x503B98), the script's GameOver op (0x56F264), 0x57FD50, the up-cut
    // (0x65DD58) and 0x48278E. Logged with the caller, so a game over that nobody expects (M7: the
    // guest entering sh1e after the train crash) says where it came from.
    constexpr uintptr_t kStartGameOverSites[] = {0x48278E, 0x4FED6D, 0x5037F1, 0x503A31, 0x503B98, 0x56F264, 0x57FD50, 0x65DD58};
    constexpr uintptr_t kUpCutTimeoutSite = 0x65DD58;
    void __fastcall Hook_InitGameOver(::game::gui::sGameOver* mgr, void* /*edx*/, ::game::chara::uCharaBase* unit, int cause)
    {
#ifdef _MSC_VER
        auto site = reinterpret_cast<uintptr_t>(_ReturnAddress()) - 5;
#else
        auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - 5;
#endif
        auto players = ::game::chara::sPlayer::m_instance;
        const char* who = "another unit";
        if (players != nullptr && unit == players->mpControlled)
            who = "the controlled player";
        else if (players != nullptr && unit == players->mpPartner)
            who = "the partner";
        // The up-cut panel's own timeout (0x65D3E0): on the guest the TimeAttack timer only shows the
        // host's, whose running out ends the game on both PCs (M8).
        if (site == kUpCutTimeoutSite && StoryTimerFollows())
        {
            Log("coop: game over requested by 0x%08X for %s (cause %d): refused, the host's timer decides", static_cast<unsigned>(site), who, cause);
            return;
        }
        Log("coop: game over requested by 0x%08X for %s (cause %d)", static_cast<unsigned>(site), who, cause);
        mgr->initGameOver(unit, cause);
    }

    // Script op 0x27 SetEnemyFlag (0x577970): yields (0 = run again next frame) while our spawn owns
    // 0x59C320's load state, so it can't finish with our resources and set its own flag.
    constexpr uintptr_t kEvCmdSetEnemyFlag = 0x577970; // hooked: cEventCmd::evCmd_SetEnemyFlag, in the op table
    constexpr int kEvCmdSetEnemyFlagIndex = 0x27;
    uint32_t s_setEnemyFlagYields;
    int __cdecl Hook_EvCmdSetEnemyFlag(::game::script::EV_CONTEXT* t)
    {
        if (s_spawnOwnsLoad && !s_pendingSpawns.empty())
        {
            if (s_setEnemyFlagYields++ % 300 == 0)
                Log("coop: sync: script SetEnemyFlag waits: a synced enemy flag is loading its resources");
            return 0;
        }
        return ::game::script::cEventCmd::evCmd_SetEnemyFlag(t);
    }

    // --- Only the host writes the save file (M9 policy; M11: the clear save and every other write) ------
    // cSaveManager (*0xDCC018 + 0x20) runs one op at a time from its dispatch 0x6133D0: op 1 0x612AD0
    // (a new, empty file: all 20 slots blank), op 2 0x612C40 (deletes the file: 0x8B3170 -> 0x8B35C0,
    // ISteamRemoteStorage vtable +0xC FileDelete), ops 3/4 0x613080 (execSave: a slot, a copy, the whole
    // file 0x15 for the options, 0x18 all slots) and op 5/6 (load). Ops 1, 3 and 4 write the whole save
    // file (0x8B3280) from this PC's mirror at +0x23A7C8, op 2 deletes it. A guest that joined from
    // the title screen never read the file, so its mirror shows every slot as "No Data" (seen after the
    // ending, M11); a write from there would replace the shared save with blanks. On one PC both
    // instances share the Steam account's data0.bin. execSave itself only writes while the save header's
    // owner (+0xA0/+0xA4) is this Steam user (0x612600), else result 5 and no write. On the guest the
    // three dispatch calls refuse every write op the same way: result (+0x0C) 5, step (+0x08) 0, so the
    // op ends next frame and the screen shows its own failure. The exception is the Options menu's save (op 3,
    // slot 0x15, uGUIOptionTop::move 0x5C7E42): refused, it showed "Failed to save" (message 0x11/0x11) and the
    // options in data0.bin were lost at the next start; it goes through unless sync::GuestMayWriteSave says no.
    // Hook sites: the dispatch's calls of execCreate, execDestroy and execSave.
    constexpr uintptr_t kExecCreate = 0x612AD0, kExecDestroy = 0x612C40, kExecSave = 0x613080;
    constexpr uintptr_t kExecCreateSite = 0x6133E0, kExecDestroySite = 0x6133E8, kExecSaveSite = 0x6133F0;
    constexpr uintptr_t kExecLoad = 0x612E30, kExecLoadSite = 0x6133F8; // op 5 (cSaveManager::execLoad)

    // Follow-ups (16 Dec 2026): an options save (op 3, slot 0x15) in a game that never read the save file (a guest that
    // joined before its title read it): the file is read first, as the typewriter's save does (op 5 type 0x16: the
    // mirror and the slot list, nothing applied), then the options save goes on in the same op slot. Without the read
    // the game refused it (result 5: the header's owner is 0) and the blank mirror would replace every slot.
    struct OptionsAfterRead
    {
        bool active = false;
        int32_t slot = 0;
        int32_t storeMode = 0;
        uint64_t startMs = 0;
    } s_optionsAfterRead;
    constexpr int32_t kSaveResultRefused = 5; // as execSave's owner check (0x612600)

    bool GuestNoSave() { return GetConfig().session && !IsHost(); }

    // Both instances use one data0.bin: a UDP session to this PC (the one-PC test rig, or lobby=local).
    bool SaveFileShared()
    {
        const auto& cfg = GetConfig();
        return !cfg.steam && sync::IsLoopbackPeer(cfg.peer.c_str()) && !SaveRedirected();
    }

    // This PC has no save file (open items day, 16 Dec 2026): a read said so (result 3: the title's boot read, whose
    // "Create save data?" the guest answers No, or a typewriter's read). Cleared once a write made one.
    bool s_saveFileMissing;
    constexpr int32_t kSaveResultNoFile = 3;

    // Test session fixes (16 Dec 2026): the guest saves at a typewriter, as in single player, to its own save file.
    // The save screen reads only the file's header before it saves (op 6, 0x612A10: "Loading content" and the
    // owner check), and execSave writes the whole file from the mirror. A guest that joined from the title never
    // read its mirror (every slot "No Data", the owner 0: result 5, or its other saves blanked), and on one PC
    // the host's saves since its boot read aren't in it. So the guest's typewriter reads the file into the mirror
    // first (load 0x16: mirror and records, nothing applied to the game; SyncTypewriterRead), and only then,
    // while that save screen is open (not the clear save's), its execSave of one slot goes through.
    enum class TypewriterRead
    {
        Idle,
        Reading,
        Creating, // the read found no save file: a new one first (op 1), as the title's "Create save data?" Yes does
        Done,
    };
    TypewriterRead s_twState = TypewriterRead::Idle;

    // This PC's own options (OwnOptionsTick, below): not applied yet, being read, or done.
    enum class OwnOptions
    {
        Idle,
        Reading,
        Done,
    };
    OwnOptions s_ownOptions = OwnOptions::Idle;
    uint64_t s_ownOptionsStartMs;

    // The options save in a game whose options were never the file's (sync_glue's read first): each option is the
    // file's, except those this Options visit changed (the game's now differ from the copy the list took when it
    // opened, uOptionManager::mStartConfig). The game takes the result, and the save writes it.
    void MergeOwnOptions(::game::save::cSaveManager* save)
    {
        auto config = ::game::config::sGameConfig::m_instance;
        auto sub = ::game::gui::sSubMenu::m_instance;
        auto manager = sub != nullptr ? sub->mpOption : nullptr;
        if (config == nullptr || manager == nullptr)
            return;
        ::game::config::sGameConfig::SaveData file, now, merged;
        std::memcpy(&file, save->mFileHeader + 8, sizeof(file)); // the system data starts with the options
        config->outputSaveData(now);
        int changed = 0;
        for (size_t i = 0; i < sizeof(merged.mWords) / sizeof(merged.mWords[0]); i++)
        {
            bool mine = now.mWords[i] != manager->mStartConfig.mWords[i];
            merged.mWords[i] = mine ? now.mWords[i] : file.mWords[i];
            changed += mine ? 1 : 0;
        }
        config->inputSaveData(merged);
        s_ownOptions = OwnOptions::Done;
        Log("coop: sync: the options save: this game's options were never the file's: the file's kept, %d changed here "
            "(control type %d)",
            changed, static_cast<int>(config->mControlType));
    }
    const void* s_twThread; // the save point's script thread
    uint64_t s_twStartMs;
    uint64_t s_typewriterReadMs; // the typewriter read the file (0: no)
    uint64_t s_saveScreenMs;     // the save screen's last update (Hook_SaveScreen)

    bool TypewriterSaveAllowed(const ::game::save::cSaveManager* mgr)
    {
        auto sm = ::game::save::sSaveManager::m_instance;
        uint64_t now = NowMs64();
        // A slot (0..19), then the system data (0x15: the options, the counters; the save worker writes it right after
        // the slot, and refused it ends the save as failed).
        return s_typewriterReadMs != 0 && now - s_saveScreenMs < 1000 && sm != nullptr && sm->mSavePoint != 0x0C && mgr->mOp == 3 &&
               ((mgr->mSlot >= 0 && mgr->mSlot < 20) || mgr->mSlot == 0x15);
    }

    void RefusedSaveOp(::game::save::cSaveManager* mgr, void (::game::save::cSaveManager::*orig)())
    {
        using ::game::save::cSaveManager;
        const auto& cfg = GetConfig();
        sync::SaveOpQuery q;
        q.exec = orig == &cSaveManager::execCreate ? sync::SaveExec::Create : orig == &cSaveManager::execDestroy ? sync::SaveExec::Destroy : sync::SaveExec::Save;
        q.op = mgr->mOp;
        q.slot = mgr->mSlot;
        q.firstStep = mgr->mStep == 1;
        q.session = cfg.session;
        q.guest = GuestNoSave();
        q.saveSlotOnly = SaveRedirected() ? -1 : cfg.saveSlotOnly; // a redirected file is the test's own
        q.typewriter = q.exec == sync::SaveExec::Save && TypewriterSaveAllowed(mgr);
        q.typewriterCreate = s_twState == TypewriterRead::Creating;
        q.slotBorrowed = s_slotBorrowed;
        q.fileShared = SaveFileShared();
        // No file on this PC: the title said so (its create prompt), the typewriter's read found none, or nothing was read or
        // made in this process and the storage has none (a guest that joined before its title read the file: the header has
        // no owner, and a save would end with result 5, "Failed to save"). With a file there, nothing is made (it would
        // replace that file).
        q.fileMissing = s_saveFileMissing || (mgr->fileOwner() == 0 && SaveFileExists() == 0);
        auto refuse = [&](int32_t result)
        {
            mgr->mResult = result;
            mgr->mStep = 0;
        };
        // The options save in a game that never read the file while one exists: the file is read first (Hook_ExecLoad
        // turns the op back into this save when the read is done). Not when the verdict refuses it anyway.
        if (q.exec == sync::SaveExec::Save && q.firstStep && mgr->mOp == 3 && mgr->mSlot == 0x15 && !SaveFileReadHere() &&
            !s_optionsAfterRead.active && SaveFileExists() == 1)
        {
            sync::SaveVerdict v = sync::DecideSaveOp(q);
            if (v == sync::SaveVerdict::Run || v == sync::SaveVerdict::GuestOptions)
            {
                s_optionsAfterRead = {true, mgr->mSlot, mgr->mStoreMode, NowMs64()};
                mgr->mOp = 5;
                mgr->mSlot = 0x16;
                mgr->mStoreMode = 0;
                mgr->mResult = 0;
                mgr->mStep = 1;
                Log("coop: sync: the options save: this game never read the save file: it is read first (op 5 type 0x16), then "
                    "the save goes on");
                return;
            }
        }
        switch (sync::DecideSaveOp(q))
        {
        case sync::SaveVerdict::Run:
            if (q.firstStep && q.exec == sync::SaveExec::Create)
                s_saveFileMissing = false;
            (mgr->*orig)();
            return;
        case sync::SaveVerdict::RefuseTestSlot:
            // The test guard (save_slot_only=): no other slot, no new or deleted file.
            Log("coop: sync: save op %d (slot %d) refused: save_slot_only=%d (a test)", mgr->mOp, mgr->mSlot + 1, cfg.saveSlotOnly + 1);
            refuse(kSaveResultRefused);
            return;
        case sync::SaveVerdict::SkipSystemData:
            // The save worker's second write is the system data (type 0x15, 0x6139F0: the options and sGameInfo's records
            // from this game, the owner set only after the copy). In a co-op typewriter save it isn't written, on either
            // PC: the file keeps the system data it had (the slot's write keeps the header the read brought, mSystem is
            // that same copy). Reported as done (result 0), so the save screen says the save worked.
            Log("coop: sync: typewriter save: the system data (type 0x15) not written: the file keeps its own");
            refuse(0);
            return;
        case sync::SaveVerdict::GuestTypewriter:
            Log("coop: sync: the guest saves at a typewriter: slot %d of its own save file (read %llu ms before)", mgr->mSlot + 1,
                static_cast<unsigned long long>(NowMs64() - s_typewriterReadMs));
            (mgr->*orig)();
            return;
        case sync::SaveVerdict::GuestCreate:
            Log("coop: sync: the guest's typewriter: this PC has no save file: a new one (op 1), then the save");
            s_saveFileMissing = false;
            (mgr->*orig)();
            return;
        case sync::SaveVerdict::GuestOptionsCreate:
            // No file yet, so nothing in it to keep: the new file (op 1) is written with this game's system data, the
            // options just set included (execCreate's storeSystemData 0x6139F0), and this user as its owner. The op is
            // run as op 1 from here on (the request's state is create's: slot 0x15, step 1).
            Log("coop: sync: the options are saved on the guest: this PC has no save file yet: a new one with them (op 3 -> op 1)");
            s_saveFileMissing = false;
            mgr->mOp = 1;
            mgr->execCreate();
            return;
        case sync::SaveVerdict::GuestOptions:
            // The Options menu's save (op 3, slot 0x15): this PC's options, written into its own file.
            Log("coop: sync: the options are saved on the guest (op %d, slot 0x%X)", mgr->mOp, mgr->mSlot);
            if (mgr->fileOwner() == 0)
                Log("coop: sync: note: this PC's save file was never read here (joined before the title read it): the game will refuse the write (result 5)");
            (mgr->*orig)();
            return;
        case sync::SaveVerdict::Refuse: break;
        }
        Log("coop: sync: save op %d (slot %d) refused: only the host writes the save file in co-op", mgr->mOp, mgr->mSlot);
        refuse(kSaveResultRefused);
        StoryNoteOnlyHostSaves();
    }
    void __fastcall Hook_ExecCreate(::game::save::cSaveManager* mgr) { RefusedSaveOp(mgr, &::game::save::cSaveManager::execCreate); }
    void __fastcall Hook_ExecDestroy(::game::save::cSaveManager* mgr) { RefusedSaveOp(mgr, &::game::save::cSaveManager::execDestroy); }
    void __fastcall Hook_ExecSave(::game::save::cSaveManager* mgr) { RefusedSaveOp(mgr, &::game::save::cSaveManager::execSave); }
    void __fastcall Hook_ExecLoad(::game::save::cSaveManager* mgr)
    {
        mgr->execLoad();
        if (!s_optionsAfterRead.active || mgr->mOp != 5 || mgr->mStep != 0)
            return;
        OptionsAfterRead o = s_optionsAfterRead;
        s_optionsAfterRead = {};
        if (mgr->mResult != 0)
        {
            Log("coop: sync: the options save: reading the save file first failed (result %d): not saved", mgr->mResult);
            return;
        }
        // The system data as the file has it, as the typewriter's read leaves it. Without it (16 Dec 2026, evening) the
        // save wrote the file's header from an empty mSystem, its owner 0 included: no game could read the file again
        // (result 5, the owner check 0x612600), and every start came up with the default options.
        std::memcpy(mgr->mSystem, mgr->mFileHeader, sizeof(mgr->mSystem));
        // This game's options were never the file's (it joined from its title's "Press any key", and OwnOptionsTick
        // hasn't run yet): the save keeps the file's options and takes only what this Options visit changed.
        if (!enhanced::SavedOptionsApplied() && s_ownOptions != OwnOptions::Done)
            MergeOwnOptions(mgr);
        // The read is done (the next call would end op 5): the options save from its first step, in the same op slot, so
        // the Options screen sees one op that ends with the save's result.
        mgr->mOp = 3;
        mgr->mSlot = o.slot;
        mgr->mStoreMode = o.storeMode;
        mgr->mResult = 0;
        mgr->mStep = 1;
        Log("coop: sync: the options save: the save file read first (%llu ms): the save goes on",
            static_cast<unsigned long long>(NowMs64() - o.startMs));
    }

    // The game's own save captures the game with 0x6136D0 too (its only callers, in the save op
    // 0x613080): the players' nodes are put right first (FixPlayerNodes), or the save has the same
    // partner missing as a resync had.
    constexpr uintptr_t kSaveCaptureSites[] = {0x6131E1, 0x6131F9};
    void __fastcall Hook_StoreGameData(::game::save::cSaveManager* mgr, void* /*edx*/, int slot)
    {
        enhanced::coop::RemotePlace elsewhere;
        bool apart = false, lifted = false;
        Guarded([&] {
            if (GetConfig().session)
            {
                PreparePartnerForRecord("save");
                lifted = enhanced::coop::SpectatorParkForCapture(true);
            }
            apart = FixPlayerNodes("save", &elsewhere);
        });
        mgr->storeGameData(slot);
        if (lifted)
            Guarded([] { enhanced::coop::SpectatorParkForCapture(false); });
        if (apart && slot >= 0 && slot < 20)
            Guarded([&]
            {
                PlacePartner(mgr->mRecords[slot], elsewhere, "save");
                PlacePartner(mgr->mMirror[slot], elsewhere, "save (file mirror)");
            });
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
    // else 0x0C, close), 0x0B to the title (0x5D3B50: sArea +0x28 jump(0xDCC140)). On the guest
    // the clear save's screen goes from page 3 straight to page 10 with +0x3E4 set: the game's own
    // "return to title without saving", without showing the list. Only a save screen reaches page 3
    // (the title's Load Game goes 2 -> 7), and the save point 0x0C is set only for the clear save.
    constexpr uintptr_t kSaveScreenMoveSlot = 0xCE0800, kSaveScreenMove = 0x5D2A70; // uGUISave's vtable +0x20: update
    constexpr uint8_t kSavePointClear = 0x0C;

    void __fastcall Hook_SaveScreen(::game::gui::uGUISave* screen)
    {
        s_saveScreenMs = NowMs64();
        Guarded([&]
        {
            auto mgr = ::game::save::sSaveManager::m_instance;
            if (!GuestNoSave() || mgr == nullptr || mgr->mSavePoint != kSavePointClear || screen->mMode != 3 || screen->mStep != 0)
                return;
            screen->mToTitle = 1;
            screen->mMode = 10;
            screen->mStep = 0;
            Log("coop: sync: the clear save's Save Game list: only the host saves in co-op; to the title without saving here");
            StoryNoteOnlyHostSaves();
        });
        screen->move();
    }

    // The title at boot (0x5EBAD0, state +0x27C): state 0x14 reads the save file (op 6); result 3 (no
    // file) goes to 0x15, "Create save data?" (0x5EAB80, jumped to from 0x5EBBE9), whose Yes requests op 1
    // (0x613BE0 from 0x5EAA40) and, refused on the guest, ended in "Failed to create save data" (0x18 ->
    // state 6) at every boot of a guest PC without data0.bin (M11 review). The guest answers No for the
    // player: the "No" path of 0x16 (0x5EC388: the title menu's 0x881860(0x0B, 0) on +0x360, state 6),
    // with no message and no write. (Not reached in game here: both instances share one data0.bin.)
    // The site is the title switch's tail jump (`pop esi; jmp 0x5EAB80`).
    constexpr uintptr_t kTitleCreatePrompt = 0x5EAB80, kTitleCreatePromptSite = 0x5EBBE9; // uGUITitle::createPrompt

    void __fastcall Hook_TitleCreatePrompt(::game::gui::uGUITitle* title)
    {
        if (!GuestNoSave())
        {
            title->createPrompt();
            return;
        }
        // Open items day (16 Dec 2026): where this PC's file is its own, the first typewriter or Options save makes it.
        s_saveFileMissing = true;
        Log("coop: sync: no save file on this PC: not created now (%s)",
            SaveFileShared() ? "the co-op guest never writes the host's save file" : "the first save here makes it: a typewriter or the Options");
        if (auto menu = title->mpMenu)
            menu->set(0x0B, false);
        title->mState = 6;
    }

    // --- The results' counts as the team's (team_stats.h, open items day 16 Dec 2026) ---------------------------------
    // The three increments of the results' counts read sGameInfo::getGameState right before `inc word [eax+n]`: their
    // calls go through a hook that counts the increment for the other player, then returns the state as before.
    constexpr uintptr_t kGetGameState = 0x59CF40;
    constexpr uintptr_t kKillCountSite = 0x417CD4;     // sEnemy::notifyEnemyDead: a kill by the main player (+0x12)
    constexpr uintptr_t kShotCountSite = 0x4FA7CA;     // cPlayerThink::notifyAttack(player, weapon): a shot (+0x14)
    constexpr uintptr_t kRecoveryCountSite = 0x404293; // sAchievementUnlocker::onUseItem: a recovery item used (+0x16)
    // notifyAttack (`ret 8`) did `sub esp, 8` before the call: its first argument, the player who fired, is 0x10 above
    // the hook's return address.
    constexpr size_t kShotPlayerArgOffset = 0x10;
    sync::TeamStatsSync s_teamStats;
    ::game::game_info::GameState s_otherShots; // a shot of the other player's puppet counts here, not in the game
    uint32_t s_otherShotsSkipped;
    int s_teamLastPhase = -1;
    // The play time the results show, held from the staff roll on (the game's clock runs on through the staff roll and the
    // results, at each PC's own frame rate): the host's at its staff roll; -1 outside the ending.
    float s_endTime = -1.0f;

    bool TeamStatsLive() { return s_session != nullptr && s_join == Join::Synced; }

    ::game::game_info::GameState* __fastcall Hook_KillCount(::game::game_info::sGameInfo* gi)
    {
        if (TeamStatsLive())
            s_teamStats.OnLocal(sync::Stat::Kill);
        return gi->getGameState();
    }
    ::game::game_info::GameState* __fastcall Hook_ShotCount(::game::game_info::sGameInfo* gi)
    {
        // A shot replayed by the other player's puppet: that player's own PC counts it and sends it. Every shot of this
        // player's own character counts here.
        auto shooter = *reinterpret_cast<void* const*>(static_cast<const uint8_t*>(_AddressOfReturnAddress()) + kShotPlayerArgOffset);
        auto players = ::game::chara::sPlayer::m_instance;
        bool own = players == nullptr || players->mpControlled == nullptr || shooter == players->mpControlled;
        if (!own && GetConfig().session)
        {
            if (s_otherShotsSkipped++ % 50 == 0)
                Log("coop: sync: results: a shot of the other player's puppet: not counted here (its own PC counts it; %u so far)", s_otherShotsSkipped);
            return &s_otherShots;
        }
        if (TeamStatsLive())
            s_teamStats.OnLocal(sync::Stat::Shot);
        return gi->getGameState();
    }
    ::game::game_info::GameState* __fastcall Hook_RecoveryCount(::game::game_info::sGameInfo* gi)
    {
        if (TeamStatsLive())
            s_teamStats.OnLocal(sync::Stat::Recovery);
        return gi->getGameState();
    }

    ::game::game_info::GameState* GameCounts()
    {
        auto gi = ::game::game_info::sGameInfo::m_instance;
        return gi != nullptr && CurrentArea() == Area::Game ? gi->getGameState() : nullptr;
    }

    void OnTeamStats(const std::vector<uint8_t>& payload)
    {
        sync::TeamStats m;
        if (!sync::Decode(payload, m))
        {
            Log("coop: sync: results: a malformed TeamStats (%zu bytes)", payload.size());
            return;
        }
        auto gs = GameCounts();
        if (gs == nullptr)
            return; // not in a game: the next game's counts come from its start (a new game or the host's record)
        if (m.kind == sync::TeamStatsKind::Add)
        {
            sync::StatCounts c{gs->mKillCount, gs->mShotCount, gs->mRecoveryCount};
            auto n = sync::AddRemote(c, m);
            gs->mKillCount = n.kills;
            gs->mShotCount = n.shots;
            gs->mRecoveryCount = n.recoveries;
            if (m.kills != 0 || m.recoveries != 0)
                Log("coop: sync: results: the other player's +%u kill(s), +%u shot(s), +%u recover(ies): kills %u, shots %u, recoveries %u",
                    m.kills, m.shots, m.recoveries, n.kills, n.shots, n.recoveries);
            return;
        }
        if (IsHost())
            return;
        float t;
        std::memcpy(&t, &m.playTimeBits, sizeof(t));
        Log("coop: sync: results: the host's saves %u and play time %.0f frames shown here (were %d, %.0f)", m.saves, t, gs->mSaveCount,
            gs->mPlayTime);
        gs->mSaveCount = static_cast<int32_t>(m.saves);
        gs->mPlayTime = t;
        s_endTime = t; // held from here (TeamStatsTick)
    }

    // Every late frame: what this player added goes to the other one; the host's saves and time at the ending.
    void TeamStatsTick(Area area)
    {
        if (!TeamStatsLive())
        {
            s_teamStats.Reset();
            s_teamLastPhase = -1;
            s_endTime = -1.0f;
            return;
        }
        sync::Outbox out;
        s_teamStats.Flush(out);
        auto rc = ::game::room::sRoomControl::m_instance;
        int phase = area == Area::Game && rc != nullptr ? rc->mPhases.mPhase : -1;
        if (IsHost() && sync::HostTotalsDue(s_teamLastPhase, phase))
            if (auto gs = GameCounts())
            {
                uint32_t bits;
                std::memcpy(&bits, &gs->mPlayTime, sizeof(bits));
                sync::Post(out, sync::SyncMessage::TeamStats, sync::TeamStatsSync::HostTotals(static_cast<uint32_t>(gs->mSaveCount), bits));
                if (s_endTime < 0.0f)
                    s_endTime = gs->mPlayTime;
                Log("coop: sync: results: room phase %d: the host's saves %d and play time %.0f frames sent (kills %u, shots %u, recoveries %u)", phase,
                    gs->mSaveCount, gs->mPlayTime, gs->mKillCount, gs->mShotCount, gs->mRecoveryCount);
            }
        s_teamLastPhase = phase;
        // Both results show the same time: the clock held at the host's staff-roll time (a safe default; in single player
        // the staff roll's time counts too, and it differs with each PC's frame rate and skip).
        // The held time is the game's: forgotten outside a game (the title after the ending, a load). The guest's can come
        // before its own staff roll.
        auto held = GameCounts();
        if (held == nullptr)
            s_endTime = -1.0f;
        else if (s_endTime >= 0.0f && InEnding())
            held->mPlayTime = s_endTime;
        Send(out);
    }

    void InstallTeamStats()
    {
        int n = 0;
        n += PatchCall(kKillCountSite, kGetGameState, reinterpret_cast<void*>(&Hook_KillCount)) ? 1 : 0;
        n += PatchCall(kShotCountSite, kGetGameState, reinterpret_cast<void*>(&Hook_ShotCount)) ? 1 : 0;
        n += PatchCall(kRecoveryCountSite, kGetGameState, reinterpret_cast<void*>(&Hook_RecoveryCount)) ? 1 : 0;
        Log("coop: sync: the results' kills, shots and recoveries are the team's: count sites %d/3", n);
    }

    // ---- One item box for both players (box_sync.h) ----
    box::BoxSync s_boxSync;
    bool s_boxLive;            // the last tick saw TeamStatsLive (a session past its join)
    uint32_t s_boxGeneration;  // ItemBoxContents' number at the last tick
    std::vector<box::BoxChange> s_boxOut; // this player's changes, sent at the next tick
    bool s_boxFullDue;         // host: the guest asked for the whole box; guest: ask the host for it
    // Follow-ups (16 Dec 2026): the box is one player's at a time (box_sync.h BoxLock), and while it is open here each
    // change goes at once (s_boxSent: the box as the last change sent left it).
    box::BoxLock s_boxLock;
    bool s_boxWasOpen;
    bool s_boxSentValid;
    std::vector<box::Item> s_boxSent;
    uint64_t s_boxHeartbeatMs; // the last frame a save point op asked for or held the box (SyncBoxLockHeartbeat)
    bool s_boxTestOpen;        // CoopTest 46: open the box once the lock is ours
    uint64_t s_boxNoteMs;

    std::vector<box::Item> BoxItemsOf(const ItemBoxItems& pairs)
    {
        std::vector<box::Item> out;
        for (const auto& [id, count] : pairs)
            out.push_back(box::Item{id, count});
        return out;
    }
    ItemBoxItems PairsOf(const std::vector<box::Item>& items)
    {
        ItemBoxItems out;
        for (const box::Item& item : items)
            out.emplace_back(item.id, item.count);
        return out;
    }
    std::vector<sync::BoxItem> WireOf(const std::vector<box::Item>& items)
    {
        std::vector<sync::BoxItem> out;
        for (const box::Item& item : items)
            if (out.size() < sync::BoxItems::kMaxItems)
                out.push_back(sync::BoxItem{item.id, item.count});
        return out;
    }
    std::vector<box::Item> ItemsOf(const std::vector<sync::BoxItem>& wire)
    {
        std::vector<box::Item> out;
        for (const sync::BoxItem& item : wire)
            out.push_back(box::Item{item.id, item.count});
        return out;
    }

    void ApplyBoxResult(const box::BoxSync::Result& r, const char* what)
    {
        if (r.missing != 0)
            Log("coop: sync: item box: %d item(s) the other player took were not in the box here (both took them)", r.missing);
        if (!r.replace)
            return;
        if (!ItemBoxReplace(PairsOf(r.contents)))
            Log("coop: sync: item box: error: could not set the box (%s)", what);
        else
            Log("coop: sync: item box: %s: %zu item(s) now", what, r.contents.size());
    }

    void SendLockMessages(std::vector<box::BoxLock::Send>& msgs)
    {
        if (msgs.empty())
            return;
        sync::Outbox out;
        for (const auto& m : msgs)
        {
            sync::BoxItems b;
            b.kind = static_cast<sync::BoxItemsKind>(m.msg);
            b.seq = m.seq;
            sync::Post(out, sync::SyncMessage::BoxItems, b);
        }
        msgs.clear();
        Send(out);
    }

    // The player here can't have the box now: a short note (once per 2 s).
    void BoxBusyNote(bool timedOut)
    {
        uint64_t now = NowMs64();
        Log("coop: sync: item box: %s", timedOut ? "the host didn't answer: no box now" : "the other player is using it: not opened here");
        if (now - s_boxNoteMs < 2000)
            return;
        s_boxNoteMs = now;
        InviteShowNote(timedOut ? "The item box can't be opened now." : "The other player is using the item box.", 2.5f);
    }

    void BoxLockRelease(const char* why)
    {
        bool held = s_boxLock.HeldHere() || s_boxLock.Asking();
        std::vector<box::BoxLock::Send> msgs;
        s_boxLock.Release(msgs);
        SendLockMessages(msgs);
        if (held)
            Log("coop: sync: item box: given back (%s)", why);
    }

    // The typewriter's choice (item_box=typewriter): the box only with the lock, which its save point asked for.
    bool OnTypewriterChoice(bool boxChosen)
    {
        if (!s_boxLive)
            return true;
        if (!boxChosen)
        {
            BoxLockRelease("the typewriter's choice wasn't the box");
            return true;
        }
        if (s_boxLock.HeldHere())
            return true;
        BoxLockRelease("the box was refused");
        BoxBusyNote(s_boxLock.TimedOut());
        return false;
    }

    // The box screen closed here (itembox.cpp, game thread).
    void OnBoxClosed(const ItemBoxItems& atOpen, const ItemBoxItems& atClose)
    {
        bool sent = s_boxSentValid;
        s_boxSentValid = false;
        s_boxWasOpen = false;
        if (!s_boxLive)
            return;
        box::BoxChange change;
        auto r = s_boxSync.OnLocalClose(BoxItemsOf(atOpen), BoxItemsOf(atClose), change, sent ? &s_boxSent : nullptr);
        if (!change.Empty())
        {
            Log("coop: sync: item box: closed here: -%zu +%zu item(s), sent", change.removed.size(), change.added.size());
            s_boxOut.push_back(std::move(change));
        }
        else
            Log("coop: sync: item box: closed here (its changes went while it was open)");
        ApplyBoxResult(r, "the other player's changes made while it was open");
        // The host's box came while it was open: a change of this player's still on its way then isn't in it, but is
        // in the host's box now (BOX-1b). Asked for after this close's change, it settles it.
        if (r.full && !IsHost())
            s_boxFullDue = true;
        BoxLockRelease("its box closed");
    }

    void OnBoxItems(const std::vector<uint8_t>& payload)
    {
        sync::BoxItems m;
        if (!sync::Decode(payload, m))
        {
            Log("coop: sync: item box: a malformed BoxItems (%zu bytes)", payload.size());
            return;
        }
        if (!ItemBoxEnabled())
            return; // the mods differ (the join checks their hash)
        if (sync::IsLockKind(m.kind))
        {
            if (!s_boxLive)
                return;
            s_boxLock.SetRole(IsHost());
            std::vector<box::BoxLock::Send> msgs;
            s_boxLock.OnMessage(static_cast<box::LockMsg>(m.kind), m.seq, msgs);
            for (const auto& a : msgs)
                Log("coop: sync: item box: the other player asked for it (request %u): %s", a.seq,
                    a.msg == box::LockMsg::Grant ? "theirs" : "this player has it");
            if (m.kind == sync::BoxItemsKind::LockGrant || m.kind == sync::BoxItemsKind::LockBusy)
                Log("coop: sync: item box: the host's answer to request %u: %s%s", m.seq,
                    m.kind == sync::BoxItemsKind::LockGrant ? "ours" : "the host's player has it",
                    s_boxLock.HeldHere() || m.kind == sync::BoxItemsKind::LockBusy ? "" : " (an old request: ignored)");
            if (m.kind == sync::BoxItemsKind::LockRelease)
                Log("coop: sync: item box: the other player gave it back (request %u)", m.seq);
            SendLockMessages(msgs);
            return;
        }
        bool open = ItemBoxIsOpen();
        if (m.kind == sync::BoxItemsKind::Request)
        {
            if (IsHost())
                s_boxFullDue = true; // the next tick sends the whole box
            return;
        }
        if (m.kind == sync::BoxItemsKind::Full)
        {
            if (IsHost())
                return;
            ApplyBoxResult(s_boxSync.OnRemoteFull(ItemsOf(m.added), open, open && s_boxSentValid ? &s_boxSent : nullptr),
                           "the host's box");
            if (open)
                Log("coop: sync: item box: the host's box waits until the box here closes");
            return;
        }
        ItemBoxItems now;
        ItemBoxContents(now);
        box::BoxChange c{ItemsOf(m.removed), ItemsOf(m.added)};
        ApplyBoxResult(s_boxSync.OnRemoteChange(c, open, BoxItemsOf(now)), "the other player's change");
        if (open)
            Log("coop: sync: item box: the other player's change (-%zu +%zu) waits until the box here closes", c.removed.size(), c.added.size());
    }

    // Every late frame: this player's changes go out; the host sends its whole box when the guest joins and after
    // its own load or new game; the guest asks for it after its own.
    void BoxTick()
    {
        if (!ItemBoxEnabled())
            return;
        bool live = TeamStatsLive();
        ItemBoxItems now;
        uint32_t generation = ItemBoxContents(now);
        bool joined = live && !s_boxLive;
        s_boxLive = live;
        bool open = ItemBoxIsOpen();
        if (open && !s_boxWasOpen)
        {
            s_boxSent = BoxItemsOf(now); // the box as it opened
            s_boxSentValid = true;
        }
        s_boxWasOpen = open;
        if (!live)
        {
            s_boxSync.Reset();
            s_boxOut.clear();
            s_boxGeneration = generation;
            s_boxLock.Reset();
            s_boxTestOpen = false;
            s_boxSentValid = false;
            return;
        }
        s_boxLock.SetRole(IsHost());
        uint64_t nowMs = NowMs64();
        // CoopTest 46: the box opens the way a box save point opens it, the lock first; asked for on a playable frame
        // (as a player at the save point), so a grant doesn't come while a box is still closing.
        if (s_boxTestOpen && !open && (s_boxLock.Asking() || enhanced::CanRequestWarp()))
        {
            std::vector<box::BoxLock::Send> msgs;
            auto a = s_boxLock.Try(nowMs, msgs);
            SendLockMessages(msgs);
            if (a != box::Acquire::Waiting)
            {
                s_boxTestOpen = false;
                if (a == box::Acquire::Busy)
                    BoxBusyNote(s_boxLock.TimedOut());
                else
                {
                    const char* reason = "";
                    if (!ItemBoxDebugOpen(&reason))
                    {
                        Log("coop: sync: test (CoopTest 46): the box didn't open: %s", reason);
                        BoxLockRelease("the box didn't open");
                    }
                    else
                    {
                        Log("coop: sync: test (CoopTest 46): the box is ours: opened");
                        open = true; // its changes are tracked from the next tick
                    }
                }
            }
            else
                s_boxHeartbeatMs = nowMs;
        }
        // The lock held with no box open and no save point asking for it (a typewriter's run that ended some other way).
        if ((s_boxLock.HeldHere() || s_boxLock.Asking()) && !open && !s_boxTestOpen && nowMs - s_boxHeartbeatMs > 1500)
            BoxLockRelease("no box open and no save point asking for it");
        sync::Outbox out;
        // While the box is open here, each change goes at once (the other PC's box is closed: this player has it).
        if (open && s_boxSentValid)
        {
            ItemBoxItems liveItems;
            if (ItemBoxLiveContents(liveItems))
            {
                std::vector<box::Item> cur = BoxItemsOf(liveItems);
                box::BoxChange c = box::Diff(s_boxSent, cur);
                if (!c.Empty())
                {
                    Log("coop: sync: item box: open here: -%zu +%zu item(s), sent", c.removed.size(), c.added.size());
                    s_boxOut.push_back(std::move(c));
                    s_boxSent = std::move(cur);
                }
            }
        }
        for (const box::BoxChange& c : s_boxOut)
            sync::Post(out, sync::SyncMessage::BoxItems, sync::BoxItems{sync::BoxItemsKind::Change, WireOf(c.removed), WireOf(c.added)});
        s_boxOut.clear();
        if (joined || s_boxFullDue || generation != s_boxGeneration)
        {
            bool asked = s_boxFullDue;
            s_boxFullDue = false;
            if (IsHost())
            {
                // With the box open here, `now` is the box at the open (ItemBoxContents): the box as the changes
                // posted above left it goes instead, or a guest that joined or loaded now had the change twice (BOX-1).
                std::vector<box::Item> whole = open && s_boxSentValid ? s_boxSent : BoxItemsOf(now);
                sync::Post(out, sync::SyncMessage::BoxItems, sync::BoxItems{sync::BoxItemsKind::Full, {}, WireOf(whole)});
                Log("coop: sync: item box: the whole box sent (%zu item(s)%s%s)", whole.size(), joined ? ", the guest joined" : "",
                    open && s_boxSentValid ? ", open here: as it is now" : "");
            }
            else
            {
                // Also at the join: the host's box sent when the host saw the join can come before this game loaded the
                // host's record, whose load empties the box (seen at a rejoin with the box open: the guest's box stayed
                // empty). Asked for once live, it comes after the load.
                sync::Post(out, sync::SyncMessage::BoxItems, sync::BoxItems{sync::BoxItemsKind::Request, {}, {}});
                Log("coop: sync: item box: %s: the host's box asked for",
                    joined ? "joined" : asked ? "its box came while it was open here" : "replaced here (a load or a new game)");
            }
            s_boxGeneration = generation;
        }
        Send(out);
    }

    void InstallSaveGuard()
    {
        int n = 0;
        n += PatchCall(kExecCreateSite, kExecCreate, reinterpret_cast<void*>(&Hook_ExecCreate)) ? 1 : 0;
        n += PatchCall(kExecDestroySite, kExecDestroy, reinterpret_cast<void*>(&Hook_ExecDestroy)) ? 1 : 0;
        n += PatchCall(kExecSaveSite, kExecSave, reinterpret_cast<void*>(&Hook_ExecSave)) ? 1 : 0;
        n += PatchCall(kExecLoadSite, kExecLoad, reinterpret_cast<void*>(&Hook_ExecLoad)) ? 1 : 0;
        int captures = 0;
        for (auto site : kSaveCaptureSites)
            captures += PatchCall(site, kStoreGameData, reinterpret_cast<void*>(&Hook_StoreGameData)) ? 1 : 0;
        int screens = PatchCall(kTitleCreatePromptSite, kTitleCreatePrompt, reinterpret_cast<void*>(&Hook_TitleCreatePrompt), 0xE9) ? 1 : 0;
        {
            auto slot = reinterpret_cast<uintptr_t*>(kSaveScreenMoveSlot);
            void* hook = reinterpret_cast<void*>(&Hook_SaveScreen);
            if (*slot == kSaveScreenMove && WriteMemory(slot, &hook, sizeof(hook)))
                screens++;
        }
        Log("coop: save guard (%s): save ops %d/4, clear-save list and create prompt %d/2, the players' nodes before a save %d/2",
            IsHost() ? "host: saves as usual" : "guest: never writes", n, screens, captures);
    }

    // ---- M19: the start caption together, Load Game in step (caption_sync.h) ---------------------------
    // sRoomControl's start step (0x60EA10, state +0x120): state 0 calls 0x60F710 (from 0x60EA2F), which sets
    // up the room's start and opens the start caption (0x60F760: sGameGUI::openTimed 0x5D5080 at 0x60F8E0,
    // id sRoomControl +0x138) and returns true; state 1 (0x60FCE0) waits until the caption is closed, then
    // the room plays (states 2..6). The hook holds state 0 (returns false: the step runs again next frame)
    // until both games are there.
    constexpr uintptr_t kLoadRoomFirstInitSite = 0x60EA2F, kLoadRoomFirstInit = 0x60F710; // sRoomControl::loadRoomFirstInit
    // The caption is sGameGUI's uGUIInGameMessage.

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

    ::game::gui::uGUIInGameMessage* CaptionMessage()
    {
        auto gui = ::game::gui::sGameGUI::mpInstance;
        return gui != nullptr ? gui->mpInGameMessage : nullptr;
    }

    int RoomStartState()
    {
        auto rc = ::game::room::sRoomControl::m_instance;
        return rc != nullptr && CurrentArea() == Area::Game ? static_cast<int32_t>(rc->mStartState) : -1;
    }

    // Closes the start caption now, as its own end does: phase 5 with no hold time left and "show again"
    // off; its next update hides the text (0x5BD980) and goes to 6, then 7, and the room starts (measured:
    // the room plays 0.15 s after, instead of 9 s). False = no caption on screen yet.
    bool CloseCaptionNow()
    {
        auto msg = CaptionMessage();
        if (msg == nullptr || RoomStartState() != 1)
            return false;
        int32_t phase = msg->mPhase;
        if (phase != 0 && phase != 5)
            return false;
        msg->mAgain = 0;
        msg->mHoldLeft = 0.0f;
        msg->mPhase = 5;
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
    // (sSaveManager +0x24, the slot applyGameData loads). Not a capture: the game isn't set up for one before
    // its first playable frame (the save function crashed at 0x522AF0 from the room start's step).
    bool TakeLoadRecord()
    {
        auto save = SaveObject();
        auto mgr = ::game::save::sSaveManager::m_instance;
        s_loadRecord.clear();
        if (save == nullptr || mgr == nullptr)
            return false;
        int32_t slot = mgr->mSlot;
        if (slot < 0 || slot >= 20)
        {
            Log("coop: sync: load: no slot to send (sSaveManager +0x24 = %d): the record joins at the first playable frame", slot);
            return false;
        }
        const uint8_t* record = save->mMirror[slot];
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
        // A save made with the players apart: the guest builds its own character's room and controls it
        // (as the capture's record does). Unswapped, the guest's scene was the host's room, its own
        // character in a second scene there (16 Dec 2026, a save with Rebecca in dm0b and Billy in tr21).
        bool guestIsBilly = Opt().character != enhanced::coop::PlayerCharacter::Billy;
        if (sync::SwapRecordPlayersFor(s_loadRecord.data(), s_loadRecord.size(), guestIsBilly))
            Log("coop: sync: load %u: the characters are in different rooms: the record's players swapped for the guest (%s)",
                s_loadFollow.Serial(), guestIsBilly ? "Billy" : "Rebecca");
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
        if (s_self == SelfReload::Loading)
        {
            // The hand-back's reload of this game (SyncReloadWithPartnerAt): its caption is this game's alone.
            s_selfCaptionClose = true;
            Log("coop: sync: the reload with the partner in its own room: its start caption skipped");
            return;
        }
        if (!Opt().sync || IsHost())
            return;
        auto& c = Caption();
        if (!sync::SkipJoinCaption(sync::Player::Guest, s_join == Join::Loading, JoinHoldPending(), c.Stage()))
            return;
        s_captionSkipPending = true;
        Log("coop: sync: joining the host's game: its start caption skipped here (a join; tick %llu)",
            static_cast<unsigned long long>(NowMs64()));
    }

    bool __fastcall Hook_LoadRoomFirstInit(::game::room::sRoomControl* roomControl, void* /*edx*/)
    {
        bool hold = false;
        Guarded([&] {
            hold = CaptionReached();
            if (!hold && s_followInit && s_caption.Holding())
                ResetCaption("the room start goes on: the hold is dropped");
        });
        if (hold)
            return false;
        bool opened = roomControl->loadRoomFirstInit();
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

    // The reload of the last save after a game over (deathreload.cpp) in a session: the host's only, followed by the guest
    // (pause_death.h). Asked at the game over's exit (game thread).
    const char* DeathReloadBlockedByCoop()
    {
        death::ReloadState s;
        s.session = enhanced::coop::Enabled() && GetConfig().session;
        s.host = IsHost();
        s.connected = net::GetState() == net::State::Connected;
        s.follows = Opt().sync && Opt().join;
        s.gameFromRecord = s_gameFromRecord;
        return death::ReloadBlockedBy(s);
    }

    // The host's reload: the guest keeps its title hidden until the host's Load Game comes (or shows it if the load failed).
    void OnDeathReload(bool reloading, int slot)
    {
        if (!enhanced::coop::Enabled() || !GetConfig().session || !IsHost() || net::GetState() != net::State::Connected || !Opt().sync)
            return;
        sync::NewGameAck m;
        m.serial = ++s_deathReloadSerial;
        m.following = reloading ? 1 : 0;
        auto bytes = sync::Encode(m);
        bool ok = net::SendReliable(static_cast<uint16_t>(sync::SyncMessage::DeathReload), bytes.data(), bytes.size());
        Log("coop: death: %s (slot %d): told the guest (%s)", reloading ? "reloading" : "no reload", slot + 1, ok ? "ok" : "send failed");
    }

    // Esc opens the pause menu in plain play (pausemenu.cpp), but not an Esc the co-op code pressed itself (pause_death.h).
    const char* PauseEscBlockedByCoop()
    {
        death::EscState s;
        s.session = enhanced::coop::Enabled() && GetConfig().session;
        if (s.session)
        {
            s.injecting = StoryInjectingInput();
            s.remoteGameOver = s_remoteGameOver;
        }
        return death::EscBlockedBy(s);
    }

    void InstallSyncHooks()
    {
        if (!GetConfig().session)
            return;
        enhanced::SetPauseEscBlocker(&PauseEscBlockedByCoop);
        enhanced::SetDeathReloadBlocker(&DeathReloadBlockedByCoop);
        enhanced::SetDeathReloadObserver(&OnDeathReload);
        InstallSaveGuard();
        AddVectoredExceptionHandler(1, CrashLogger);
        {
            constexpr uintptr_t kReleaseAssert = 0x401F50;
            const uint8_t expected[] = {0x81, 0xEC, 0x80, 0x03, 0x00, 0x00};
            if (std::memcmp(reinterpret_cast<const void*>(kReleaseAssert), expected, sizeof(expected)) == 0)
            {
                uint8_t jump[5] = {0xE9};
                int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_ReleaseAssertEntry) - (kReleaseAssert + 5));
                std::memcpy(jump + 1, &rel, 4);
                Log("coop: fatalAssert logger: %s", WriteMemory(reinterpret_cast<void*>(kReleaseAssert), jump, 5) ? "ok" : "failed");
            }
        }
        if (!Opt().sync)
            return;
        int n = 0;
        for (auto site : kDeleteItemSites)
            n += PatchCall(site, kDeleteItem, reinterpret_cast<void*>(&Hook_DeleteItem)) ? 1 : 0;
        int m = 0;
        for (auto site : kCreateItemSites)
            m += PatchCall(site, kCreateItem, reinterpret_cast<void*>(&Hook_CreateItem)) ? 1 : 0;
        Log("coop: sync: pickup call sites hooked %d/4, drop call sites %d/2", n, m);
        InstallTeamStats();
        ItemBoxSetCloseListener(&OnBoxClosed); // one item box for both players (box_sync.h)
        ItemBoxSetChoiceListener(&OnTypewriterChoice); // the box one player's at a time
        {
            auto slot = reinterpret_cast<uintptr_t*>(kTitleMoveSlot);
            void* hook = reinterpret_cast<void*>(&Hook_TitleMove);
            bool ok = *slot == kTitleMove && WriteMemory(slot, &hook, sizeof(hook));
            Log("coop: sync: title screen update hooked (the new-game follow): %s", ok ? "ok" : "FAILED");
        }
        Log("coop: sync: room start hooked (the start caption together, M19): %s",
            PatchCall(kLoadRoomFirstInitSite, kLoadRoomFirstInit, reinterpret_cast<void*>(&Hook_LoadRoomFirstInit)) ? "ok" : "FAILED");
        int g = 0;
        for (auto site : kStartGameOverSites)
            g += PatchCall(site, kInitGameOver, reinterpret_cast<void*>(&Hook_InitGameOver)) ? 1 : 0;
        Log("coop: game over call sites hooked %d/%zu", g, sizeof(kStartGameOverSites) / sizeof(kStartGameOverSites[0]));
        {
            auto slot = reinterpret_cast<void**>(&::game::script::sEventScript::sOps[kEvCmdSetEnemyFlagIndex].mpHandler);
            int ok = 0;
            if (reinterpret_cast<uintptr_t>(*slot) == kEvCmdSetEnemyFlag)
            {
                void* hook = reinterpret_cast<void*>(&Hook_EvCmdSetEnemyFlag);
                ok = WriteMemory(slot, &hook, sizeof(hook)) ? 1 : 0;
            }
            Log("coop: sync: SetEnemyFlag op serialized with the enemy flag spawns: %d/1", ok);
        }
        InstallEnemyHooks();
        InstallEffectHooks();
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
        case sync::SyncMessage::DeathReload:
        {
            sync::NewGameAck m;
            if (IsHost() || !sync::Decode(payload, m))
                break;
            s_deathHold.OnHost(m.following != 0, NowMs64());
            Log("coop: death: %s", m.following != 0 ? "the host reloads its last save after the game over: this title stays hidden until its Load Game comes"
                                                     : "the host doesn't reload a save (no slot), or its load failed: the title opens its menu");
            break;
        }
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
        int32_t state = area == Area::Title && s_titleObject != nullptr ? s_titleObject->mState : -1;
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
    constexpr uint32_t kTimerPaused = 4;           // game::utility::GameTimer::mFlags
    constexpr int kFailSound = 0x805;
    bool s_attractPausedByUs;

    void __fastcall Hook_TitleMove(::game::gui::uGUITitle* title)
    {
        s_titleObject = title;
        int32_t before = title->mState;
        title->move();
        int32_t after = title->mState;
        bool linked = !IsHost() && net::GetState() == net::State::Connected;
        if (invite::TitleRefusesChoice(before, after, linked))
        {
            title->mState = before;
            ::game::gui::uGameGUI::SC_FXReq(kFailSound);
            Log("coop: title: %s refused: this game follows the host's (it comes back when the connection drops)",
                after == invite::kTitleNewGame ? "New Game" : "Load Game");
        }
        uint32_t timer = title->mIdleTimer.mFlags;
        if (invite::AttractOff(after, linked) && (timer & kTimerPaused) == 0)
        {
            title->mIdleTimer.mFlags = timer | kTimerPaused;
            s_attractPausedByUs = true;
            Log("coop: title: the attract demo is off while linked to the host");
        }
        else if (s_attractPausedByUs && !linked)
        {
            // In any title state: the bit is only ours (the game leaves it clear), and the link can drop
            // while the guest is in the main menu.
            title->mIdleTimer.mFlags = timer & ~kTimerPaused;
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

    void SelfReloadTick()
    {
        Area a = CurrentArea();
        uint64_t now = NowMs64();
        if (s_self == SelfReload::ToTitle)
        {
            // Open items day (16 Dec 2026): given up only while the game never reached the title (it plays on, the
            // partner comes back next to the player). At the title the record is this player's game: given up there,
            // the player sat at the title with its game gone. A title held in a save step (a key at "Press any key"
            // starts the title's read) or a busy save manager is waited out however long it takes.
            if (a != Area::Title && now - s_selfStartMs > 30000)
            {
                Log("coop: sync: hand-back: the reload didn't reach the title in 30 s: given up (this game plays on)");
                s_self = SelfReload::Idle;
                s_selfRecord.clear();
                return;
            }
            if (a != Area::Title)
                return;
            if (!TitleReadyForLoad() || now < s_testReloadHoldMs)
            {
                if (now - s_selfWaitLogMs > 30000)
                {
                    s_selfWaitLogMs = now;
                    Log("coop: sync: hand-back: the reload waits at the title (%llu ms; title state 0x%X%s)",
                        static_cast<unsigned long long>(now - s_selfStartMs), s_titleObject != nullptr ? s_titleObject->mState : -1,
                        SaveManagerBusy() ? ", the save manager busy" : "");
                }
                return;
            }
            if (!LoadRecord(s_selfRecord))
            {
                if (!s_selfBusyLogged)
                    Log("coop: sync: hand-back: the save manager is busy; the reload waits");
                s_selfBusyLogged = true;
                return;
            }
            s_selfRecord.clear();
            // Review S6: this is this PC's own game, not the other player's record. LoadRecord marked it as one, so a
            // death after the hand-back was refused; and the game start would track the borrowed spare slot (the
            // user's other save once it goes back): the slot this game was saved to or loaded from stays tracked.
            s_nextGameFromRecord = false;
            enhanced::DeathReloadKeepSlotOnLoadOf(s_borrowedSlot);
            s_self = SelfReload::Loading;
            s_selfRoomStarting = false;
            s_loadSawOtherArea = false;
            Log("coop: sync: hand-back: loading this game again (%llu ms after the session's end)", static_cast<unsigned long long>(now - s_selfStartMs));
            return;
        }
        // Its own flag: the session's CaptionTick drops s_captionSkipPending on the frame it is set (the area is still
        // aInGameStart, the start state the old room's). The close waits for the game area and start state 1.
        if (s_selfCaptionClose && a == Area::Game && (CloseCaptionNow() || (s_selfRoomStarting && RoomStartState() >= 2)))
            s_selfCaptionClose = false;
        // Done once the loaded room's start has run: its state is seen below 2 first (right after the area change it
        // still reads the old room's).
        int start = RoomStartState();
        if (a == Area::Game && s_loadSawOtherArea && start >= 0 && start < 2)
            s_selfRoomStarting = true;
        if (s_selfRoomStarting && a == Area::Game && start >= 2)
        {
            s_self = SelfReload::Idle;
            s_selfCaptionClose = false;
            Log("coop: sync: hand-back: reloaded in %llu ms: the other player's character is the AI partner in its own room",
                static_cast<unsigned long long>(now - s_selfStartMs));
        }
        else if (now - s_selfStartMs > 60000)
        {
            Log("coop: sync: hand-back: the reload didn't finish in 60 s");
            s_self = SelfReload::Idle;
            s_selfCaptionClose = false;
        }
    }

    void SyncSlotTick()
    {
        if (s_goTitleWhy != nullptr && !SaveManagerBusy())
        {
            const char* why = s_goTitleWhy;
            Guarded([&] { SyncGoToTitle(why); });
        }
        if (s_self != SelfReload::Idle)
            Guarded([] { SelfReloadTick(); });
        if (!s_slotBorrowed && !s_guestLoadPending)
            return;
        Guarded([] { SlotTick(CurrentArea()); });
    }

    void SyncDebugHoldReload(uint32_t ms)
    {
        s_testReloadHoldMs = NowMs64() + ms;
        Log("coop: sync: debug: the hand-back reload's title counts as busy for %u ms", ms);
    }

    void SyncDebugBusyCapture(uint32_t ms)
    {
        s_testCaptureBusyMs = NowMs64() + ms;
        Log("coop: sync: debug: the record capture counts as busy for %u ms", ms);
    }

    bool SyncReloadWithPartnerAt(const RemotePlace& place)
    {
        if (s_self != SelfReload::Idle)
            return false;
        auto area = ::mt::sArea::mpInstance;
        if (area == nullptr || CurrentArea() != Area::Game)
            return false;
        std::vector<uint8_t> record;
        if (!CaptureRecord(record, &place, true))
        {
            Log("coop: sync: hand-back: the save manager is busy: no reload");
            return false;
        }
        char room[16];
        enhanced::FormatRoomCode(place.room, room);
        s_selfRecord = std::move(record);
        s_self = SelfReload::ToTitle;
        s_selfStartMs = NowMs64();
        s_selfWaitLogMs = s_selfStartMs;
        s_selfBusyLogged = false;
        Log("coop: sync: hand-back: the other player's character goes back to %s, where it was: this game reloads itself with it "
            "there (through the title, as a resync)",
            room);
        area->jump(&::game::area::aTitle::DTI);
        return true;
    }

    int SyncTypewriterRead(const void* thread)
    {
        auto save = SaveObject();
        if (save == nullptr)
            return -1;
        uint64_t now = NowMs64();
        bool busy = save->mOp != 0 || save->mStep != 0;
        // A read for another save point, or an old one (its save point ended some other way): read again.
        if (s_twState == TypewriterRead::Done && (thread != s_twThread || now - s_typewriterReadMs > 5000))
            s_twState = TypewriterRead::Idle;
        switch (s_twState)
        {
        case TypewriterRead::Idle:
            s_typewriterReadMs = 0;
            if (busy || !save->load(0x16))
                return 0; // another op runs: the next frame
            s_twState = TypewriterRead::Reading;
            s_twThread = thread;
            s_twStartMs = now;
            return 0;
        case TypewriterRead::Reading:
            if (busy)
            {
                if (now - s_twStartMs < 15000)
                    return 0;
                Log("coop: sync: typewriter: the save file's read didn't end in 15 s: no save here");
                s_twState = TypewriterRead::Idle;
                return -1;
            }
            if (sync::TypewriterCreatesFile(save->mResult, GuestNoSave(), SaveFileShared()))
            {
                // Open items day (16 Dec 2026): no save file on this PC (a guest PC that never saved, or a "Create save
                // data?" answered No): a new one first, as the title's Yes does; then the save as with a file.
                s_saveFileMissing = true;
                int32_t readResult = save->mResult; // create() starts a new op
                if (!save->create())
                    return 0;
                Log("coop: sync: typewriter: this PC has no save file (read result %d): a new one first (op 1)", readResult);
                s_twState = TypewriterRead::Creating;
                s_twStartMs = now;
                return 0;
            }
            if (save->mResult != 0)
            {
                Log("coop: sync: typewriter: reading the save file failed (result %d): no save here", save->mResult);
                s_twState = TypewriterRead::Idle;
                return -1;
            }
            // The system data as the file has it, as the title's read leaves it (applySystemData, without applying the
            // options to the game): a game that never read the file (a guest that joined from the title, a test host's
            // debug New Game) has none, and the slot's write copies its first dword into the file's header. 16 Dec 2026:
            // the guest's typewriter save wrote the file with that empty system data (its second write, type 0x15),
            // the owner 0 included, and no game could read the shared data0.bin until it was written again.
            std::memcpy(save->mSystem, save->mFileHeader, sizeof(save->mSystem));
            s_twState = TypewriterRead::Done;
            s_typewriterReadMs = now;
            Log("coop: sync: typewriter: the save file read first (%llu ms; op 5 type 0x16: the mirror and the slot list, nothing "
                "applied to the game)",
                static_cast<unsigned long long>(now - s_twStartMs));
            return 1;
        case TypewriterRead::Creating:
            if (busy)
            {
                if (now - s_twStartMs < 15000)
                    return 0;
                Log("coop: sync: typewriter: the new save file wasn't made in 15 s: no save here");
                s_twState = TypewriterRead::Idle;
                return -1;
            }
            if (save->mResult != 0)
            {
                Log("coop: sync: typewriter: making the save file failed (result %d): no save here", save->mResult);
                s_twState = TypewriterRead::Idle;
                return -1;
            }
            // The new file: 20 blank slots in the mirror, the system data from this game with this user as the owner, in
            // mSystem and the file's header both (execCreate's storeSystemData). The save goes on as after a read.
            s_saveFileMissing = false;
            s_twState = TypewriterRead::Done;
            s_typewriterReadMs = now;
            Log("coop: sync: typewriter: a new save file made (%llu ms): the save goes on", static_cast<unsigned long long>(now - s_twStartMs));
            return 1;
        case TypewriterRead::Done:
            return 1;
        }
        return -1;
    }

    void SyncTypewriterEnd()
    {
        s_twState = TypewriterRead::Idle;
        s_typewriterReadMs = 0;
    }

    uint64_t SyncLoadWaitMs()
    {
        if (s_loadWaitSinceMs == 0 || s_pendingRecord.empty() || IsHost())
            return 0;
        return NowMs64() - s_loadWaitSinceMs;
    }

    bool SyncSelfReloadBusy() { return s_self != SelfReload::Idle; }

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
        int32_t state = s_titleObject != nullptr ? s_titleObject->mState : kTitleStart;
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
        auto area = ::mt::sArea::mpInstance;
        Area a = CurrentArea();
        if (area == nullptr || (a != Area::Game && a != Area::InGameStart))
            return;
        // Test session fixes (16 Dec 2026): not in the middle of a save screen's read or write (its box would stay
        // open, and the file half written); SyncSlotTick jumps once the save manager is idle.
        if (SaveManagerBusy())
        {
            if (s_goTitleWhy == nullptr)
                Log("coop: going to the title screen once the save manager is idle: %s", why);
            s_goTitleWhy = why;
            return;
        }
        s_goTitleWhy = nullptr;
        enhanced::coop::CloseLeftoverGameBox("this game goes to the title screen");
        Log("coop: going to the title screen: %s", why);
        area->jump(&::game::area::aTitle::DTI);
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
        if (SwapQueueMessage(type, payload)) // hold to swap (0x196..0x198, coop.cpp)
            return true;
        if (!sync::IsSyncMessage(type))
            return false;
        // The other player's counts (team_stats.h): as they come, in any game frame (menus, events, the ending).
        if (type == static_cast<uint16_t>(sync::SyncMessage::TeamStats))
        {
            if (Opt().sync)
                Guarded([&] { OnTeamStats(payload); });
            return true;
        }
        // The other player's item box changes (box_sync.h): as they come; a change waits while the box here is open.
        if (type == static_cast<uint16_t>(sync::SyncMessage::BoxItems))
        {
            if (Opt().sync)
                Guarded([&] { OnBoxItems(payload); });
            return true;
        }
        // M14: the new-game follow and the opening's skip vote are handled as they come, outside the
        // session (which doesn't run yet). This is the game thread (OnLateFrame's receive).
        if (type == static_cast<uint16_t>(sync::SyncMessage::NewGame) || type == static_cast<uint16_t>(sync::SyncMessage::NewGameAck) ||
            type == static_cast<uint16_t>(sync::SyncMessage::OpeningSkip) ||
            (type >= static_cast<uint16_t>(sync::SyncMessage::LoadGame) && type <= static_cast<uint16_t>(sync::SyncMessage::CaptionSkip)) ||
            type == static_cast<uint16_t>(sync::SyncMessage::DeathReload))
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
                if (area == Area::InGameStart)
                {
                    s_bagReturns.clear(); // this is a new inventory from the game or a save record
                    s_gameFromRecord = s_nextGameFromRecord;
                    s_nextGameFromRecord = false;
                }
                if (area == Area::Title)
                {
                    s_titleSinceMs = NowMs64();
                    s_titleAfterGameOver = s_gameOverSent || s_remoteGameOver;
                    // Session feedback (16 Dec 2026 evening, item 17): the guest's own Quit Game put it back in the host's
                    // game (its title asked for the host's game, below). A guest that quits leaves the session now.
                    if (enhanced::TakePlayerQuit() && !IsHost())
                    {
                        if (enhanced::coop::LeaveSessionAfterQuit())
                            connected = false; // the title asks the host for nothing more (below)
                        else
                            enhanced::Log("coop: sync: the guest quit to its title: a session set up by the command line stays (its title asks for the host's game)");
                    }
                }
                else if (area == Area::InGameStart)
                    enhanced::TakePlayerQuit(); // a game starts: an older Quit Game is no quit of it
                // Host: a New Game starts (aInGameStart, mode 0): offer it to the guest. A load (mode 1)
                // joins by the save record, as before.
                auto gameState = ::game::game_info::sGameInfo::m_instance;
                if (IsHost() && area == Area::InGameStart && gameState != nullptr)
                {
                    int32_t mode = gameState->mMode;
                    // Messages from the game before are void (the guest's answer to this one comes after).
                    s_inbox.Clear();
                    if (s_session != nullptr || s_join != Join::Idle)
                        ResetSession("a new game starts");
                    Follow().Reset();
                    ResetCaption("a game starts");
                    if (mode == 0 && connected && Opt().join)
                    {
                        sync::Outbox out;
                        uint8_t difficulty = static_cast<uint8_t>(gameState->mDifficulty);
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
            // The guest's title stays hidden while the host reloads its last save after the game over.
            if (!IsHost())
            {
                bool hold = s_deathHold.Update(connected, area == Area::Title, NowMs64());
                if (auto end = s_deathHold.TakeEnd(); end != death::TitleHold::End::None)
                    Log("coop: death: the title hold ends (%s)", death::EndName(end));
                enhanced::DeathReloadHoldTitle(hold);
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
            {
                FlushHeldBags(false);
                PumpSpawns();
            }
            else if (!s_pendingSpawns.empty() || s_spawnOwnsLoad || s_heldBags[0] || s_heldBags[1])
            {
                // A spawn that waited belongs to the game that just ended (game over, title, load).
                enhanced::Log("coop: sync: dropping %zu waiting enemy flag(s): the game area ended", s_pendingSpawns.size());
                DropPendingSpawns();
            }
            // Shared death: our room phase went to 14 by itself (our player died).
            if (Opt().sharedDeath)
            {
                auto rc = ::game::room::sRoomControl::m_instance;
                int phase = area == Area::Game && rc != nullptr ? rc->mPhases.mPhase : -1;
                // The guest's title stays hidden from its shared game over until the host's word (pause_death.h).
                if (phase == kPhaseDead && !IsHost() && connected && s_join == Join::Synced && !s_deathArmed)
                {
                    s_deathArmed = true;
                    s_deathHold.OnGameOver(NowMs64());
                    Log("coop: death: game over in the session: this title stays hidden until the host says whether it reloads its last save");
                }
                if (phase != kPhaseDead)
                {
                    if (area != Area::Game)
                    {
                        s_gameOverSent = false;
                        s_remoteGameOver = false;
                        s_deathArmed = false;
                    }
                }
                else if (!s_gameOverSent && (!connected || (!IsHost() && s_join != Join::Synced)))
                {
                    // A death while alone (disconnected, or the guest's join not done) ends only this PC's game:
                    // a reconnect loads the host's game. Never sent later (it ended the host's game on a rejoin).
                    s_gameOverSent = true;
                    Log("coop: our player died while alone: this PC's game over only (not sent)");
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
                // After a game over the host may reload its last save (pause_death.h): not while it said so, and not
                // before 3 s on the title (its word may come after this title: the guest's death is seen here first).
                // Asked while the host loads, the request waited in its inbox and hard-resynced the game both had
                // just loaded together.
                bool afterDeath = s_deathHold.On() || (s_titleAfterGameOver && NowMs64() - s_titleSinceMs < 3000);
                if (area == Area::Title && !s_recordAsked && enhanced::coop::RemotePlayerRoom() >= 0 && !JoinHoldPending() &&
                    !JoinFrozen() && NowMs64() - s_connectedAtMs > 3000 && !afterDeath)
                {
                    s_recordAsked = true;
                    sync::ResyncRequest q;
                    q.blocks.push_back(sync::BlockId{sync::BlockKind::Save, 0, 0});
                    // Through the session (open items day, 16 Dec 2026): counted, as the host counts it, and after the
                    // new session's SyncRestart. Posted past the session, the host's received count stayed one ahead of
                    // our sent count, and the state hashes were never compared again.
                    sync::Outbox out;
                    s_session->LocalEvent(out, [&](sync::RoomSync&, sync::Outbox& o) { sync::Post(o, sync::SyncMessage::ResyncRequest, q); });
                    Send(out);
                    enhanced::Log("coop: sync: on the title screen: asked the host for its game (it sends it if it plays)");
                }
                // The guest at the title screen starts the game from the host's record.
                if (area == Area::Title && ReceiveRecord(NowMs64()))
                    StartGuestLoad("from the title screen");
            }
            // The host's record for this guest (a reconnect after a cut, or the guest's resync) waits for a
            // playable frame here, and the host is frozen meanwhile. After a cut this PC went on alone and may
            // sit in its own cutscene, message or menu (Movie 2 kept the host frozen for 31-34 s): the record
            // replaces this game anyway, so they are skipped or closed (the story's Esc, every 0.8 s; Enter in a message:
            // Esc doesn't answer a choice, and tr00's "who stays behind?" kept the host frozen for 54 s).
            if (!IsHost() && connected && !s_playableFrame && area == Area::Game && s_join == Join::WaitSave && s_session != nullptr &&
                ReceiveRecord(NowMs64()))
            {
                uint64_t now = NowMs64();
                if (now - s_recordEscMs > 800)
                {
                    s_recordEscMs = now;
                    if (!s_recordEscLogged)
                        enhanced::Log("coop: sync: the host's record waits for a playable frame here: Esc / Enter");
                    s_recordEscLogged = true;
                    auto rc = ::game::room::sRoomControl::m_instance;
                    bool message = rc != nullptr && rc->mPhases.mPhase == kPhaseMessage;
                    enhanced::coop::StoryPressKey(message, "the host's record waits for a playable frame");
                }
            }
            else if (s_join != Join::WaitSave)
                s_recordEscLogged = false;
            // M14 (bug 2): an event or a movie in the room has no playable frames, but its enemies'
            // states and deaths still go across (a kill can start the event that waits for it).
            if (!s_playableFrame && s_join == Join::Synced && s_session != nullptr && area == Area::Game)
            {
                auto rc = ::game::room::sRoomControl::m_instance;
                EnemyOnEventFrame(rc != nullptr ? rc->mPhases.mPhase : -1, LocalRoom());
            }
            s_playableFrame = false;
            TeamStatsTick(area);
            BoxTick();
            CaptionTick(area);
            UpdateStatusText();
        });
    }

    void SyncedStep(sync::GameFrame g, uint64_t now, bool worldRunning = true);

    void SyncStartRemoteGameOver(const char* where)
    {
        if (!s_remoteGameOver)
            return;
        s_remoteGameOver = false;
        auto players = ::game::chara::sPlayer::m_instance;
        auto local = players != nullptr ? players->mpControlled : nullptr;
        auto mgr = ::game::gui::sGameOver::m_instance;
        if (local != nullptr && mgr != nullptr && !s_gameOverSent)
        {
            s_gameOverSent = true; // don't send it back
            mgr->initGameOver(local, 0);
            Log("coop: game over started (the other player died)%s", where);
        }
    }

    // Session feedback (16 Dec 2026 evening, items 11 and 19: "the guest's controller type is reset at every start"). The
    // options (control type, vibration, volumes, brightness...) are in the save file's system data, which the title's
    // read applies (cSaveManager::applySystemData) when the player passes "Press any key". A guest that joins from that
    // screen (an invite, or the host's new game followed) never reads its file: it played with the game's defaults, and
    // its Options save then wrote those defaults over the file's options (only the setting changed was its own). So a
    // guest in game whose options were never applied in this process reads its own file as the typewriter does (op 5
    // type 0x16: the mirror, nothing applied to the game) and applies the system data, as the title would have.

    void ApplyOwnOptions(::game::save::cSaveManager* save, const char* how)
    {
        // The system data as the file has it, as the typewriter's read leaves it (mFileHeader to mSystem), then applied.
        std::memcpy(save->mSystem, save->mFileHeader, sizeof(save->mSystem));
        save->applySystemData();
        auto config = ::game::config::sGameConfig::m_instance;
        Log("coop: sync: this PC's own options applied from its save file (%s; it joined before its title read the file): "
            "control type %d",
            how, config != nullptr ? static_cast<int>(config->mControlType) : -1);
    }

    void OwnOptionsTick()
    {
        if (s_ownOptions == OwnOptions::Done || !GuestNoSave())
            return;
        auto save = SaveObject();
        if (save == nullptr)
            return;
        bool busy = SaveManagerBusy();
        if (s_ownOptions == OwnOptions::Reading)
        {
            if (busy)
            {
                if (NowMs64() - s_ownOptionsStartMs > 15000)
                {
                    Log("coop: sync: this PC's own options: the save file's read didn't end in 15 s: the game's defaults stay");
                    s_ownOptions = OwnOptions::Done;
                }
                return;
            }
            s_ownOptions = OwnOptions::Done;
            if (save->mResult != 0)
            {
                Log("coop: sync: this PC's own options: reading its save file failed (result %d): the game's defaults stay", save->mResult);
                return;
            }
            ApplyOwnOptions(save, "read now");
            return;
        }
        if (enhanced::SavedOptionsApplied())
        {
            s_ownOptions = OwnOptions::Done; // the title's read applied them
            return;
        }
        // In the game the guest joined, with the save manager free: no join load (its borrowed slot) or other read left.
        if (s_join != Join::Synced || s_slotBorrowed || s_guestLoadPending || busy || s_optionsAfterRead.active ||
            s_twState == TypewriterRead::Reading || s_twState == TypewriterRead::Creating)
            return;
        int exists = SaveFileExists();
        if (exists != 1)
        {
            s_ownOptions = OwnOptions::Done;
            if (exists == 0)
                Log("coop: sync: this PC has no save file: its options are the game's defaults");
            return;
        }
        if (SaveFileReadHere())
        {
            s_ownOptions = OwnOptions::Done;
            ApplyOwnOptions(save, "the file was read here already");
            return;
        }
        if (!save->load(0x16))
            return; // another op started: the next frame
        s_ownOptions = OwnOptions::Reading;
        s_ownOptionsStartMs = NowMs64();
    }

    // Playable frames: the sync step.
    void SyncOnPlayable()
    {
        s_playableFrame = true;
        Guarded([] { OwnOptionsTick(); });
        SyncStartRemoteGameOver("");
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
                    enhanced::coop::StorySendRunsInProgress();
                    // The record goes first: the guest replaces its game with it, then takes the
                    // FlagFull and BagState that Start queued. Only the session's SyncRestart, posted
                    // before everything, stays ahead of it: the counts start at the marker on both PCs.
                    sync::Outbox first;
                    for (auto it = s_out.begin(); it != s_out.end();)
                        if (it->type == static_cast<uint16_t>(sync::SyncMessage::Restart))
                        {
                            first.push_back(std::move(*it));
                            it = s_out.erase(it);
                        }
                        else
                            ++it;
                    s_session->SendSave(record.data(), record.size(), first);
                    for (auto& m : s_out)
                        first.push_back(std::move(m));
                    SendStoredFixedRooms(first);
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

    // Both bags can change while this player is in a menu, including while the local world is paused.
    void SyncOnMenu(bool worldRunning)
    {
        if (s_join != Join::Synced || s_session == nullptr || !Opt().sync || net::GetState() != net::State::Connected ||
            s_connection != net::ConnectionCount())
            return;
        sync::GameFrame g;
        if (!ReadFrame(g))
            return;
        s_playableFrame = worldRunning;
        SyncedStep(g, NowMs64(), worldRunning);
    }

    void SyncFixPlayerNodes(const char* why)
    {
        if (s_session != nullptr && Opt().sync)
            FixPlayerNodes(why);
    }

    bool SyncRemoteGameOverPending() { return s_remoteGameOver; }

    size_t SyncInboxCount() { return s_inbox.Count(); }
    uint64_t SyncInboxTicket() { return s_inbox.Pushed(); }
    bool SyncInboxPassed(uint64_t ticket) { return s_inbox.Removed() >= ticket; }

    // The synced part of a playable frame or a menu opened over that phase.
    void SyncedStep(sync::GameFrame g, uint64_t now, bool worldRunning)
    {
        if (worldRunning && !s_bagReturns.empty() && now >= s_nextBagReturnMs)
        {
            s_nextBagReturnMs = now + 500;
            bool returned = false;
            while (!s_bagReturns.empty() && ReturnBagItem(s_bagReturns.front()))
            {
                s_bagReturns.pop_front();
                returned = true;
            }
            if (returned && !ReadFrame(g))
                return;
        }
        if (auto rc = ::game::room::sRoomControl::m_instance; rc != nullptr && rc->mPhases.mPhase == 1 && !s_pickupGuard.Armed())
            if (auto bag = OwnBag())
                std::memcpy(s_playBag, bag->mSlots, sizeof(s_playBag));
        if (s_pickupGuard.Armed())
        {
            int32_t item = s_pickupGuard.Item();
            auto rc = ::game::room::sRoomControl::m_instance;
            bool playing = rc != nullptr && rc->mPhases.mPhase == 1;
            if (int32_t n = s_pickupGuard.Check(OwnItemCount(item), playing, now); n > 0)
                if (auto items = ::game::chara::sItem::m_instance)
                {
                    s_applyingRemote = true;
                    int r = items->mBags[Opt().character == PlayerCharacter::Billy ? 1 : 0].SubItem(item, n);
                    s_applyingRemote = false;
                    s_ownBagEdited = true;
                    enhanced::Log("coop: sync: item %d x%d came into our bag after the other player took it: taken back out (%d)", item, n, r);
                    if (!ReadFrame(g))
                        return;
                }
        }
        s_session->SetArrange(View());
        uint16_t room = LocalListRoom();
        s_session->OnLocalFrame(g, now, s_out, room == s_lastRoom || room == sync::kNoRoom);
        if (room != s_lastRoom && room != sync::kNoRoom)
        {
            s_lastRoom = room;
            SendSnapshotsFor(s_session->OnLocalRoom(room, s_out), s_out);
        }
        if (s_dropTestWanted)
        {
            s_dropTestWanted = false;
            auto players = ::game::chara::sPlayer::m_instance;
            auto local = players != nullptr ? players->mpControlled : nullptr;
            auto put = ::game::chara::sItemPut::m_instance;
            if (local != nullptr && put != nullptr)
            {
                // What the inventory's drop does (0x5E4B84): sItemPut::CreateItem through the same hook.
                int32_t item[2] = {kDropTestItem, 1};
                float pos[3] = {local->mPos[0], local->mPos[1], local->mPos[2]};
                float rot[3] = {0, 0, 0};
                Hook_CreateItem(put, nullptr, item, pos, rot);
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
        RetryAskedRecord(now);
        Send(s_out);
        if (!s_pendingRecord.empty() && !IsHost())
            StartGuestLoad("hard resync");
        if (worldRunning && s_join == Join::Synced && s_session != nullptr)
            EnemyOnPlayable(LocalRoom());

        uint32_t now32 = static_cast<uint32_t>(now);
        if (now32 - s_lastLogMs >= 5000 && Opt().netLog)
        {
            s_lastLogMs = now32;
            const auto& st = s_session->Stats();
            const auto& ds = s_session->Desync().Stats();
            enhanced::Log("coop: sync: sent %u received %u | flags applied %u bags %u nodes %u rooms %u snapshots %u | "
                         "blocks sent %u received %u requests %u | hashes compared %u busy %u, mismatches %u | restarts sent %u received %u | flags %016llX",
                         st.sent, st.received, s_flagOpsApplied, s_bagWrites, s_nodeOps, s_roomsApplied, s_snapshotsSent,
                         st.blocksSent, st.blocksReceived, st.requestsSent, ds.compared, ds.skippedBusy, ds.mismatches, st.restartsSent,
                         st.restartsReceived, static_cast<unsigned long long>(s_session->Flags().Hash()));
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

    // Hold to swap (swap.h, coop.cpp): the shared state is in step (synced, no bag change in flight, nothing waiting).
    bool SyncSwapReady(const char*& why)
    {
        why = s_session == nullptr || s_join != Join::Synced ? "the shared state isn't synced (a join or a resync)"
              : (!s_session->Bags().Idle() || !s_bagReturns.empty()) ? "a bag change is in flight"
                                                              : nullptr;
        return why == nullptr;
    }

    bool SyncSwapCharacters()
    {
        if (s_session == nullptr || !s_session->SwapLocalCharacter())
            return false;
        Log("coop: sync: swap: this PC owns %s's bag now (version %u)", Opt().character == PlayerCharacter::Billy ? "Billy" : "Rebecca",
            s_session->Bags().Version());
        return true;
    }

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
        auto flags = ::game::flag::sFlagManager::m_instance;
        if (flags == nullptr || s_session == nullptr)
            return;
        bool value = !sync::GetBit(reinterpret_cast<const uint8_t*>(flags->mBits), static_cast<uint16_t>(flag));
        flags->setWithoutCheck(static_cast<uint32_t>(flag), value ? 1 : 0);
        sync::GameFrame g;
        if (ReadFrame(g))
            s_session->Rebase(g);
        Log("coop: sync: desync test: flag 0x%03X set to %d on this PC only (not sent)", flag, value ? 1 : 0);
    }

    int SyncBoxLockTry(bool note)
    {
        if (!s_boxLive || !ItemBoxEnabled())
            return 1;
        s_boxLock.SetRole(IsHost());
        uint64_t now = NowMs64();
        s_boxHeartbeatMs = now;
        bool wasAsking = s_boxLock.Asking();
        std::vector<box::BoxLock::Send> msgs;
        auto a = s_boxLock.Try(now, msgs);
        SendLockMessages(msgs);
        if (a == box::Acquire::Waiting)
        {
            if (!wasAsking)
                Log("coop: sync: item box: a save point asks the host for it");
            return 0;
        }
        if (a == box::Acquire::Busy)
        {
            if (note)
                BoxBusyNote(s_boxLock.TimedOut());
            else
                Log("coop: sync: item box: the other player has it: this typewriter's box will be refused");
            return -1;
        }
        if (wasAsking || IsHost())
            Log("coop: sync: item box: this player has it");
        return 1;
    }

    void SyncBoxLockHeartbeat() { s_boxHeartbeatMs = NowMs64(); }

    void SyncBoxLockDone(const char* why)
    {
        if (!ItemBoxIsOpen())
            BoxLockRelease(why);
    }

    void SyncTestBoxOpen()
    {
        if (!s_boxLive)
        {
            const char* reason = "";
            if (!ItemBoxDebugOpen(&reason))
                Log("coop: sync: test (CoopTest 46): no session; the box didn't open: %s", reason);
            return;
        }
        s_boxTestOpen = true;
        Log("coop: sync: test (CoopTest 46): the box opens once it is this player's");
    }

    void SyncTestCreateSave()
    {
        // A whole-file write (op 1 writes a new, empty file from this game's copy): only a redirected file (save_file=).
        if (!SaveRedirected())
        {
            Log("coop: sync: test (CoopTest 47): refused: only with save_file= (a local test file)");
            return;
        }
        auto save = SaveObject();
        if (save == nullptr || !save->create())
        {
            Log("coop: sync: test (CoopTest 47): op 1 didn't start (no save manager, or another op runs)");
            return;
        }
        Log("coop: sync: test (CoopTest 47): op 1 started (a new, empty save file: a whole-file write; this game %s the file)",
            SaveFileReadHere() ? "read" : "never read");
    }

    void SyncTestOptionsSave()
    {
        // The options save writes the whole file: only a redirected one (save_file=), never the shared data0.bin.
        if (!SaveRedirected())
        {
            Log("coop: sync: test (CoopTest 45): refused: only with save_file= (a local test file)");
            return;
        }
        auto save = SaveObject();
        if (save == nullptr || !save->save(0x15, 0))
        {
            Log("coop: sync: test (CoopTest 45): the options save didn't start (no save manager, or another op runs)");
            return;
        }
        Log("coop: sync: test (CoopTest 45): the options save started (op 3, slot 0x15), as the Options list does");
    }
}
