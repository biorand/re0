// Co-op through Steam invites (#176): the game side of invite.h and lobby.h.
//
// * Single-player stays single-player: with no --host / --join on the command line the game
//   only keeps a private Steam lobby open and listens for invites. Nothing of co-op is hooked into the
//   game until the other player's connection is made (RuntimeSessionState: none -> armed -> live).
// * The boxes: the game's own message box (sDialog, the save screen's box) with our texts in the
//   unused group 0x11 ids (HARDUMMY in every language): a status box (type 1) or the Yes/No.
// * The join freeze (both PCs, every session): game-state flags 0x8000 (pause mode 3: every move line
//   but the box's) and 0x10 (play time), the "is frozen" check 0x402550 at its two call sites (room
//   scripts, triggers, phase changes, the up-cut timer), and the pause menu's two open sites.

#include <windows.h>

#include "coop.h"
#include "debug_state.h"
#include "invite.h"
#include "lobby.h"
#include "steam_link.h"
#include "sync_format.h"
#include "transport.h"

#include "../guard.h"
#include "../hook.h"
#include "../loader.h"
#include "../log.h"
#include "game/game_info/sGameInfo.h"
#include "game/gui/dialog/sDialog.h"
#include "game/gui/sGameGUI.h"
#include "game/room/sRoomControl.h"
#include "game/system/sAccountManager.h"
#include "game/system/sGamePause.h"
#include "game/unit/sGameUnit.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

extern "C" enhanced::coop::DebugStateData EnhancedDebugState;

namespace
{
    using namespace enhanced;
    using namespace enhanced::coop;
    using invite::Box;

    uint64_t NowMs() { return GetTickCount64(); }

    std::string Tag(uint64_t id)
    {
        char t[8];
        invite::RedactId(id, t);
        return t;
    }

    bool PatchCallSite(uintptr_t site, uintptr_t expected, void* hook)
    {
        auto p = reinterpret_cast<uint8_t*>(site);
        if (p[0] != 0xE8)
            return false;
        int32_t rel;
        std::memcpy(&rel, p + 1, 4);
        if (site + 5 + rel != expected)
            return false;
        uint8_t call[5] = {0xE8};
        int32_t to = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
        std::memcpy(call + 1, &to, 4);
        return WriteMemory(p, call, sizeof(call));
    }

    // ---- The message box (sDialog / uGUIDialog) ------------------------------------------------------

    constexpr int kTextGroupId = 0x11;               // win\hd_saveload
    constexpr int kFreeIds[] = {6, 7, 8, 9, 10, 11, 23, 24, 25, 26}; // HARDUMMY in all eight languages
    constexpr int kStatusBox = 1;


    // Our texts live here (the game's message table points into it); one buffer per id.
    char s_texts[sizeof(kFreeIds) / sizeof(kFreeIds[0])][256];
    size_t s_nextText;

    struct BoxState
    {
        Box box = Box::None;
        int id = -1;
        bool yesNo = false;
        bool persistent = false;     // reopened while wanted (the joining boxes)
        std::string name;
        uint64_t openedMs = 0;
    };
    BoxState s_box;

    constexpr const char* kNoName = "your friend"; // no Steam name (yet): capitalised at a line's start

    std::string BoxTextRaw(Box b, const std::string& name)
    {
        switch (b)
        {
        case Box::Joining: return "Joining game...";
        case Box::LeaveAndJoin: return "Leave your game and join " + name + "?\r\nProgress since your last save will be lost.";
        case Box::Mismatch: return "Can't join " + name + ":\r\nyou have a different version of Enhanced.";
        case Box::Full: return "Can't join " + name + ":\r\nsomeone else has joined already.";
        case Box::Failed: return "Couldn't join " + name + ".";
        case Box::Busy: return "You are already in a co-op game.";
        case Box::Waiting: return "Joined " + name + ".\r\nWaiting for them to start a game.";
        case Box::HostJoining: return name + " is joining...";
        case Box::HostDeclined: return name + " didn't join.";
        case Box::HostMismatch: return name + " can't join:\r\nthey have a different version of Enhanced.";
        case Box::HostJoined: return name + " joined.\r\nStart or load a game to play together.";
        case Box::HostKnock: return name + " wants to join your game.\r\nAllow?";
        case Box::Left: return name + " left the game.";
        case Box::Invite: return name; // InviteDialogText
        case Box::Note: return name;
        case Box::None: break;
        }
        return "";
    }

    std::string BoxText(Box b, const std::string& name)
    {
        std::string t = BoxTextRaw(b, name);
        if (t.rfind(kNoName, 0) == 0)
            t[0] = 'Y';
        return t;
    }

    const char* BoxName(Box b)
    {
        switch (b)
        {
        case Box::Joining: return "Joining game";
        case Box::LeaveAndJoin: return "Leave your game and join? (Yes/No)";
        case Box::Mismatch: return "a different loader";
        case Box::Full: return "the game is full";
        case Box::Failed: return "couldn't join";
        case Box::Busy: return "already in a co-op game";
        case Box::Waiting: return "waiting for a game";
        case Box::HostJoining: return "<name> is joining";
        case Box::HostDeclined: return "<name> didn't join";
        case Box::HostMismatch: return "<name> has a different loader";
        case Box::HostJoined: return "<name> joined";
        case Box::HostKnock: return "<name> wants to join your game. Allow? (Yes/No)";
        case Box::Left: return "<name> left";
        case Box::Invite: return "Steam invite";
        case Box::Note: return "note";
        case Box::None: break;
        }
        return "-";
    }

    ::game::gui::uGUIDialog* DialogGui()
    {
        auto d = ::game::gui::sDialog::m_instance;
        return d != nullptr ? d->mpGui : nullptr;
    }

    bool AnyBoxOpen()
    {
        auto gui = DialogGui();
        return gui != nullptr && gui->mOpen != 0;
    }

    bool OurBoxOpen()
    {
        auto gui = DialogGui();
        return gui != nullptr && s_box.id >= 0 && gui->mOpen != 0 && gui->mGroup == kTextGroupId && gui->mId == s_box.id;
    }

    // Points message (group 0x11, id) at `text`. False when the group isn't loaded or has no such id.
    bool PutText(int id, const char* text)
    {
        auto mgr = ::game::gui::sGameGUI::mpInstance;
        if (mgr == nullptr)
            return false;
        auto res = mgr->mpGroups[kTextGroupId];
        if (res == nullptr || mgr->mGroupRefs[kTextGroupId] == 0)
            return false;
        auto table = res->mpTexts;
        if (table == nullptr || static_cast<uint32_t>(id) >= res->mCount)
            return false;
        table[id] = text;
        return true;
    }

    // A box that couldn't open yet (an invite accepted with the game closed: +connect_lobby is handled
    // before the title's message box and texts exist): shown once they do, within a minute.
    struct PendingBox
    {
        Box box = Box::None;
        std::string name;
        bool persistent = false;
        uint64_t untilMs = 0;
    };
    PendingBox s_pendingBox;

    void ShowBox(Box b, const std::string& name, bool persistent = false, float seconds = 5.0f)
    {
        if (b == Box::None)
            return;
        bool retry = s_pendingBox.box == b && s_pendingBox.name == name;
        uint64_t until = retry ? s_pendingBox.untilMs : NowMs() + 60000;
        s_pendingBox = {};
        auto keep = [&](const char* why) {
            if (b == Box::LeaveAndJoin || b == Box::HostKnock || b == Box::Note) // a question or a note isn't put off
                return;
            if (!retry)
                Log("coop: invite: box \"%s\" waits: %s", BoxName(b), why);
            s_pendingBox = {b, name, persistent, until};
        };
        auto dialog = ::game::gui::sDialog::m_instance;
        if (dialog == nullptr || DialogGui() == nullptr)
        {
            keep("the message box isn't there yet");
            return;
        }
        size_t slot = s_nextText++ % (sizeof(kFreeIds) / sizeof(kFreeIds[0]));
        int id = kFreeIds[slot];
        std::snprintf(s_texts[slot], sizeof(s_texts[slot]), "%s", BoxText(b, name).c_str());
        bool ok = false;
        Guarded([&] { ok = PutText(id, s_texts[slot]); });
        if (!ok)
        {
            keep("message group 0x11 isn't loaded");
            return;
        }
        // The text object caches (group, id): make it read ours again.
        Guarded([&] {
            if (auto msg = DialogGui()->mpMessage)
                if (auto text = msg->mpText)
                    text->mId = -1;
        });
        bool yesNo = b == Box::LeaveAndJoin || b == Box::HostKnock;
        bool shown = false;
        Guarded([&] {
            shown = yesNo ? dialog->openSelectYesNoDialog(kTextGroupId, id, 1, 0, 1)
                          : dialog->openMessageDialog(kTextGroupId, id, kStatusBox, persistent ? 0.0f : seconds, 0, 1);
        });
        s_box.box = b;
        s_box.id = id;
        s_box.yesNo = yesNo;
        s_box.persistent = persistent;
        s_box.name = name;
        s_box.openedMs = NowMs();
        char how[24];
        std::snprintf(how, sizeof(how), "%.0f s", seconds);
        Log("coop: invite: box \"%s\" (0x11/%d, %s)%s", BoxName(b), id, yesNo ? "Yes/No, No first" : persistent ? "until closed" : how,
            shown ? "" : ": the game didn't open it");
    }

    // Every frame: a waiting box opens once the message box and its texts are there and no box is open.
    void RetryPendingBox(uint64_t now)
    {
        if (s_pendingBox.box == Box::Invite && now > s_pendingBox.untilMs - 60000 + 3000)
        {
            Log("coop: invite: box \"%s\" dropped: no box could open within 3 s", BoxName(s_pendingBox.box));
            s_pendingBox = {};
            return;
        }
        if (s_pendingBox.box == Box::None)
            return;
        if (now > s_pendingBox.untilMs)
        {
            Log("coop: invite: box \"%s\" dropped: the message box didn't come up in a minute", BoxName(s_pendingBox.box));
            s_pendingBox = {};
            return;
        }
        if (DialogGui() == nullptr || AnyBoxOpen())
            return;
        PendingBox p = s_pendingBox;
        ShowBox(p.box, p.name, p.persistent);
    }

    void CloseBox(const char* why)
    {
        s_pendingBox = {};
        if (s_box.box == Box::None)
            return;
        if (OurBoxOpen())
        {
            Guarded([&] { ::game::gui::sDialog::m_instance->closeDialog(); });
            Log("coop: invite: box \"%s\" closed (%s)", BoxName(s_box.box), why);
        }
        s_box = {};
    }

    int YesNoResult()
    {
        int r = 0;
        Guarded([&] { r = ::game::gui::sDialog::m_instance->getSelectMessageResult(); });
        return r;
    }

    // ---- Freezing ---------------------------------------------------------------------------------------

    constexpr uint32_t kFlagFreeze = 0x8000;        // sGamePause: pause mode 3 (every move line but 30)
    constexpr uint32_t kFlagPlayTime = 0x10;        // play time stops (0x59D540)
    constexpr uintptr_t kIsExecTitleReturn = 0x402550;         // hooked at its call sites: sAccountManager::isExecTitleReturn
    constexpr uintptr_t kIsExecTitleReturnSites[] = {0x610C1E, 0x65DC0A}; // sRoomControl::move, the up-cut timer
    constexpr uintptr_t kEnableGamePause = 0x600FF0;  // hooked at its call sites: sGamePause::enableGamePause
    constexpr uintptr_t kEnableGamePauseSites[] = {0x6017E1, 0x601815};


    bool s_frozen;
    bool s_roomHold; // the room phase manager (scripts, triggers, doors, menus) waits; units run (a live join)
    uint32_t s_flagsWeSet;
    uint64_t s_frozenAtMs;
    bool s_freezeHooks;

    bool __fastcall Hook_IsExecTitleReturn(::game::account::sAccountManager* account, void*)
    {
        return s_frozen || s_roomHold || account->isExecTitleReturn();
    }

    void __fastcall Hook_EnableGamePause(::game::pause::sGamePause* pause, void*)
    {
        if (s_frozen)
            return; // the pause key does nothing while frozen
        pause->enableGamePause();
    }

    void InstallFreezeHooks()
    {
        if (s_freezeHooks)
            return;
        s_freezeHooks = true;
        int busy = 0, pause = 0;
        for (auto site : kIsExecTitleReturnSites)
            busy += PatchCallSite(site, kIsExecTitleReturn, reinterpret_cast<void*>(&Hook_IsExecTitleReturn)) ? 1 : 0;
        for (auto site : kEnableGamePauseSites)
            pause += PatchCallSite(site, kEnableGamePause, reinterpret_cast<void*>(&Hook_EnableGamePause)) ? 1 : 0;
        Log("coop: freeze: \"is frozen\" call sites hooked %d/2, pause menu sites %d/2", busy, pause);
    }

    int RoomPhase()
    {
        auto rc = ::game::room::sRoomControl::m_instance;
        return rc != nullptr ? rc->mPhases.mPhase : -1;
    }

    void FreezeGame(const char* why)
    {
        if (s_frozen)
            return;
        InstallFreezeHooks();
        auto gs = ::game::game_info::sGameInfo::m_instance;
        auto unit = ::game::unit::sGameUnit::mpInstance;
        if (gs == nullptr || unit == nullptr)
        {
            Log("coop: freeze: no game state (%s); not frozen", why);
            return;
        }
        uint32_t* flags = gs->getGameState2();
        uint32_t want = kFlagFreeze | kFlagPlayTime;
        s_flagsWeSet = want & ~*flags;
        *flags |= want;
        // In this frame already, not at sGamePause's next move (it sets the same).
        unit->setPauseType(3, 1);
        s_frozen = true;
        s_frozenAtMs = NowMs();
        Log("coop: freeze: on (%s; area %d, room phase %d, flags set 0x%X; tick %llu)", why, SyncArea(), RoomPhase(), s_flagsWeSet,
            static_cast<unsigned long long>(s_frozenAtMs));
    }

    void UnfreezeGame(const char* why)
    {
        if (!s_frozen)
            return;
        s_frozen = false;
        auto gs = ::game::game_info::sGameInfo::m_instance;
        auto unit = ::game::unit::sGameUnit::mpInstance;
        if (gs != nullptr)
        {
            uint32_t* flags = gs->getGameState2();
            *flags &= ~s_flagsWeSet;
            if ((*flags & kFlagFreeze) == 0 && unit != nullptr)
                unit->setPauseType(3, 0);
        }
        s_flagsWeSet = 0;
        uint64_t now = NowMs();
        Log("coop: freeze: off after %.2f s (%s; tick %llu)", (now - s_frozenAtMs) / 1000.0, why, static_cast<unsigned long long>(now));
    }

    // ---- State --------------------------------------------------------------------------------------

    bool s_on;               // invites wanted (no explicit session, invites=1)
    bool s_initDone;
    std::unique_ptr<lobby::ILobby> s_lobby;
    bool s_local;
    uint64_t s_connectLobby;  // +connect_lobby, handled once the lobby is ready
    bool s_callbackRegistered;
    invite::GuestJoin s_guest;
    invite::HostLobby s_host;
    std::unique_ptr<invite::JoinFreeze> s_freeze;
    uint64_t s_nextMembersMs;
    struct DelayedLeave
    {
        uint64_t lobby = 0;
        uint64_t atMs = 0;
    };
    std::vector<DelayedLeave> s_leaves;
    std::string s_peerName;   // the other player (sanitized, for the boxes)
    bool s_wasConnected;
    uint64_t s_liveAtMs;
    bool s_guestWaiting;      // guest, live: no hold seen yet on this connection
    uint64_t s_yesNoAtMs;
    // Review finding 8: a friend's knock is let in only after the host's Yes.
    invite::KnockGate s_knocks;
    bool s_knockFrozen;       // the game was frozen for the knock's question
    // Late frames: the frame time (a moving average), for the guest's JoinReady.
    uint64_t s_lastFrameMs;
    float s_frameMs = 16.7f;
    int s_steadyFrames;       // frames in a row shorter than 50 ms
    // The request being handled: the lobby, the friend who invited, the host from the lobby's data.
    uint64_t s_reqLobby, s_reqFriend, s_reqHost;
    // Steam's invite dialog (bot CoopTest 13): the last ask (to tell whether the overlay opened), our 331 callback.
    uint64_t s_dialogAskedMs;
    uint64_t s_lastDialogMs;
    bool s_overlayCallback;
    // M19: the end of a live session (invite.h SessionEnd).
    invite::SessionEnd s_end;

    invite::JoinFreeze& Freeze()
    {
        sync::Player self = GetConfig().role == net::Role::Host ? sync::Player::Host : sync::Player::Guest;
        if (s_freeze == nullptr)
            s_freeze = std::make_unique<invite::JoinFreeze>(self);
        return *s_freeze;
    }

    bool SessionOn() { return Enabled() && GetConfig().session; }
    bool Connected() { return net::GetState() == net::State::Connected; }
    // The role of the session there is: the armed one's (not live yet) or the game's config.
    bool IsHostRole() { return RuntimeSessionState() == 1 ? RuntimeSessionHost() : GetConfig().role == net::Role::Host; }

    std::string Sanitized(const std::string& name) { return invite::SanitizeName(name, kNoName); }

    std::string NameFor(uint64_t id)
    {
        return s_lobby != nullptr ? Sanitized(s_lobby->NameOf(id)) : Sanitized("");
    }

    // ---- The join freeze's messages -------------------------------------------------------------------

    void ApplyFreeze(const invite::FreezeOut& o)
    {
        if (o.log != nullptr)
            Log("coop: join: %s (serial %u)", o.log, o.message.serial != 0 ? o.message.serial : Freeze().Serial());
        if (o.freeze)
            FreezeGame(IsHostRole() ? "the guest joins: the host waits for its load" : "the host's game is loaded: waiting to resume together");
        if (o.send)
        {
            auto bytes = sync::Encode(o.message);
            if (!net::SendReliable(static_cast<uint16_t>(o.type), bytes.data(), bytes.size()))
                Log("coop: join: sending 0x%03X failed", static_cast<unsigned>(o.type));
        }
        if (o.unfreeze)
        {
            UnfreezeGame(o.log != nullptr ? o.log : "resume");
            if (IsHostRole())
                SyncJoinResumed();
            if (s_box.box == Box::HostJoining || s_box.box == Box::Joining)
                CloseBox("resumed");
        }
    }

    void FreezeTick(uint64_t now)
    {
        if (!SessionOn())
            return;
        bool connected = Connected();
        if (s_wasConnected && !connected)
        {
            ApplyFreeze(Freeze().OnDisconnected());
            s_guestWaiting = false; // "<name> left" comes from SessionEndTick (M19), once the drop is final
        }
        if (!s_wasConnected && connected)
        {
            std::string peer = net::PeerName();
            if (!peer.empty())
                s_peerName = Sanitized(peer);
            s_liveAtMs = now;
            s_guestWaiting = !IsHostRole();
        }
        s_wasConnected = connected;
        if (!IsHostRole() && Freeze().Frozen())
        {
            // A message reaches this game's logic within a frame after it arrives (taken in once a frame,
            // half a frame on average); the host's own resume lands on its next frame after the wait, so
            // half a frame here. Measured on one PC: 1.5 frames resumed the guest 31 ms before the host,
            // 1 frame 15-31 ms.
            uint32_t takeIn = static_cast<uint32_t>(s_frameMs * 0.5f);
            auto o = Freeze().GuestSettled(now, s_steadyFrames >= 5, takeIn);
            if (o.send)
                Log("coop: join: our frames take %.0f ms (%d short ones in a row): the host resumes %u ms after half the round trip",
                    s_frameMs, s_steadyFrames, takeIn);
            ApplyFreeze(o);
        }
        ApplyFreeze(Freeze().Update(now));
        if (!IsHostRole() && s_guestWaiting && connected && !Freeze().HoldPending() && !Freeze().Frozen())
        {
            int area = SyncArea();
            if (area == 2 || area == 3)
            {
                s_guestWaiting = false; // the host's new game, followed: the opening plays on both
                if (s_box.box == Box::Joining)
                    CloseBox("the host's new game starts here too");
            }
            else if (now - s_liveAtMs >= 6000)
            {
                s_guestWaiting = false;
                if (RuntimeSessionState() == 2)
                    ShowBox(Box::Waiting, s_peerName);
            }
        }
        // The joining boxes stay up while the join runs (another box, an area change, may close them). After the wait
        // above: computed before it, the frame that closed the box for the host's new game opened it again, until
        // closed, and the guest's pause menu never opened (the game refuses it under a dialog; 17 Dec 2026).
        bool hostJoining = IsHostRole() && Freeze().Frozen();
        bool guestJoining = !IsHostRole() && (Freeze().HoldPending() || Freeze().Frozen() ||
                                              (s_guestWaiting && RuntimeSessionState() == 2 && now - s_liveAtMs < 6000));
        if ((hostJoining || guestJoining) && !OurBoxOpen() && !AnyBoxOpen())
            ShowBox(hostJoining ? Box::HostJoining : Box::Joining, s_peerName, true);
    }

    // ---- The guest ----------------------------------------------------------------------------------

    std::string HostName()
    {
        if (s_lobby == nullptr)
            return Sanitized("");
        if (s_local)
            return NameFor(s_reqLobby);
        return NameFor(s_reqFriend != 0 ? s_reqFriend : s_reqHost);
    }

    void ApplyGuest(const invite::GuestOut& o, uint64_t now)
    {
        if (o.log != nullptr)
            Log("coop: invite: guest: %s (lobby %s)", o.log, s_local ? std::to_string(o.lobby & 0xFFFFFFFF).c_str() : Tag(o.lobby).c_str());
        std::string host = HostName();
        if (o.enterLobby)
        {
            s_lobby->SetOwnWanted(false); // a guest isn't in a lobby of its own
            if (RuntimeSessionState() == 1 && IsHostRole())
                DisarmRuntimeSession("this game joins someone else's");
            s_host.Forget();
            // Review NET-09: a delayed leave of this lobby from the last join would take this new join out of it.
            std::erase_if(s_leaves, [&](const DelayedLeave& l) { return l.lobby == o.lobby; });
            s_lobby->Enter(o.lobby);
        }
        if (o.setMemberState)
            s_lobby->SetMemberState(o.lobby, o.memberState);
        if (o.leaveLobby && o.lobby != 0)
            s_leaves.push_back({o.lobby, now + o.leaveDelayMs});
        if (o.freeze)
        {
            // Not during an event or a movie: the freeze stops a movie's picture but not its sound
            // (seen in the opening), so they'd come apart. Room phase 1 = playing.
            if (SyncArea() == 3 && RoomPhase() == 1)
                FreezeGame("the invite's question");
            else
                Log("coop: freeze: not for the question: an event or movie plays (area %d, room phase %d)", SyncArea(), RoomPhase());
        }
        if (o.unfreeze)
            UnfreezeGame(o.goTitle ? "leaving our game for the host's" : "answered");
        if (o.goTitle)
            SyncGoToTitle("Yes: joining the host's game");
        if (o.connect)
        {
            RuntimeSession rs;
            rs.host = false;
            rs.steam = !s_local;
            std::string self = invite::SanitizeName(s_lobby->SelfName(), "Player", 31);
            for (auto& c : self)
                if (c == ';' || c == '#' || c == '=')
                    c = '_';
            rs.name = self;
            if (s_local)
            {
                const std::string& udp = s_guest.Info().udp;
                size_t colon = udp.rfind(':');
                rs.peerHost = udp.substr(0, colon);
                rs.port = static_cast<uint16_t>(colon != std::string::npos ? std::atoi(udp.c_str() + colon + 1) : 0);
            }
            else
                rs.peerSteamId = s_guest.Info().host;
            s_peerName = host;
            if (!ArmRuntimeSession(rs))
                Log("coop: invite: guest: the network didn't start");
        }
        if (o.disconnect && RuntimeSessionState() == 1)
            DisarmRuntimeSession("the host never answered");
        if (o.closeBox)
            CloseBox("answered");
        if (o.box != Box::None)
        {
            if (o.box == Box::LeaveAndJoin)
                s_yesNoAtMs = now;
            ShowBox(o.box, host, o.box == Box::Joining);
        }
        // The flow ended without a session: our own lobby opens again.
        if (s_guest.Stage() == invite::GuestStage::Idle && RuntimeSessionState() != 2)
            s_lobby->SetOwnWanted(true);
    }

    void HandleRequest(const lobby::Request& r, uint64_t now)
    {
        bool fromSteam = std::strcmp(r.source, "bot (CoopTest 9)") != 0 && std::strcmp(r.source, "+connect_lobby") != 0;
        Log("coop: invite: join request from %s: lobby %s, friend %s", r.source,
            s_local ? std::to_string(r.lobby & 0xFFFFFFFF).c_str() : Tag(r.lobby).c_str(), r.friendId != 0 ? Tag(r.friendId).c_str() : "-");
        if (s_local && fromSteam)
        {
            Log("coop: invite: lobby=local: a Steam invite is ignored");
            return;
        }
        invite::GuestContext ctx;
        ctx.explicitSession = ExplicitSession();
        int state = RuntimeSessionState();
        // A live host keeps its role; so does a host whose guest is connecting.
        ctx.sessionConnected = (state == 2 && (Connected() || IsHostRole())) || (state == 1 && IsHostRole());
        int area = SyncArea();
        ctx.inGame = area == 2 || area == 3;
        auto o = s_guest.OnRequest(r.lobby, r.friendId, ctx, now);
        if (o.enterLobby)
        {
            s_reqLobby = r.lobby;
            s_reqFriend = r.friendId;
            s_reqHost = 0;
        }
        ApplyGuest(o, now);
    }

    void PollGuest(uint64_t now)
    {
        lobby::EnterResult e;
        if (s_lobby->PollEnter(e))
        {
            invite::GuestContext ctx;
            int area = SyncArea();
            ctx.inGame = area == 2 || area == 3;
            invite::LobbyInfo info = e.ok ? s_lobby->Info(e.lobby) : invite::LobbyInfo{};
            if (e.lobby == s_reqLobby)
                s_reqHost = info.host;
            if (e.ok)
                Log("coop: invite: guest: lobby data: marker %d, loader %s, protocol %u, host %s", info.marker ? 1 : 0,
                    info.loader == LoaderVersionText() ? "the same as ours" : info.loader.empty() ? "(none)" : info.loader.c_str(), info.protocol,
                    s_local ? info.udp.c_str() : info.host != 0 ? Tag(info.host).c_str() : "(none)");
            ApplyGuest(s_guest.OnLobbyEntered(e.lobby, e.Kind(), s_lobby->CanKnock(), info, LoaderVersionText(), net::kProtocolVersion, !s_local,
                                              ctx, now),
                       now);
        }
        if (s_guest.Stage() == invite::GuestStage::Asking)
        {
            int r = YesNoResult();
            if (r == 1 || r == 2)
            {
                CloseBox(r == 1 ? "Yes" : "No");
                ApplyGuest(s_guest.OnAnswer(r == 1, now), now);
            }
            else if ((r == 3 || r == 4) && now - s_yesNoAtMs > 500)
            {
                Log("coop: invite: guest: the question was closed by something else (result %d): taken as No", r);
                s_box = {};
                ApplyGuest(s_guest.OnAnswer(false, now), now);
            }
        }
        ApplyGuest(s_guest.Update(now), now);
    }

    // ---- The host -----------------------------------------------------------------------------------

    std::string IdText(uint64_t id) { return s_local ? std::to_string(id & 0xFFFFFFFF) : Tag(id); }

    void ApplyKnock(const invite::KnockGate::Out& o, uint64_t now)
    {
        uint64_t who = o.ask != 0 ? o.ask : o.admit;
        if (o.log != nullptr)
            Log("coop: invite: host: %s (%s)", o.log, who != 0 ? IdText(who).c_str() : "-");
        if (o.closeBox)
            CloseBox("the knock's question timed out");
        if ((o.closeBox || o.admit != 0) && s_knockFrozen)
        {
            s_knockFrozen = false;
            UnfreezeGame("the knock's question is over");
        }
        if (o.ask != 0)
        {
            s_yesNoAtMs = now;
            // As the guest's question: the game holds while the box is open, unless an event or movie plays.
            if (SyncArea() == 3 && RoomPhase() == 1)
            {
                FreezeGame("the knock's question");
                s_knockFrozen = true;
            }
            ShowBox(Box::HostKnock, NameFor(o.ask));
        }
        if (o.admit != 0)
            s_lobby->Admit(o.admit);
    }

    void AnswerKnock(invite::KnockGate::Answer a, const char* why, uint64_t now)
    {
        if (a != invite::KnockGate::Answer::Closed)
            CloseBox(why);
        else
            s_box = {};
        if (s_knockFrozen)
        {
            s_knockFrozen = false;
            UnfreezeGame(why);
        }
        ApplyKnock(s_knocks.OnAnswer(a, now), now);
    }

    // Every frame. joinable: a friend can join our lobby now (WantPrivateConnect).
    void KnockTick(bool joinable, uint64_t now)
    {
        if (s_knocks.Asking() != 0)
        {
            if (!joinable)
            {
                Log("coop: invite: host: the knock's question is void: someone is joining or connected");
                CloseBox("void");
                AnswerKnock(invite::KnockGate::Answer::Closed, "void", now);
            }
            else
            {
                int r = YesNoResult();
                if (r == 1 || r == 2)
                    AnswerKnock(r == 1 ? invite::KnockGate::Answer::Yes : invite::KnockGate::Answer::No, r == 1 ? "Yes" : "No", now);
                else if ((r == 3 || r == 4) && now - s_yesNoAtMs > 500)
                    AnswerKnock(invite::KnockGate::Answer::Closed, "closed by something else", now);
            }
        }
        ApplyKnock(s_knocks.Update(now), now);
        if (!joinable)
            return;
        bool ourBox = invite::BoxBlocks(s_box.box != Box::None, now - s_box.openedMs, OurBoxOpen());
        bool canAsk = s_knocks.Asking() == 0 && !ourBox && s_pendingBox.box == Box::None && DialogGui() != nullptr && !AnyBoxOpen();
        for (uint64_t id : s_lobby->Knocks(now))
            ApplyKnock(s_knocks.OnKnock(id, canAsk && s_knocks.Asking() == 0, now), now);
    }

    void PollHost(uint64_t now)
    {
        if (now < s_nextMembersMs || s_lobby->Own() == 0 || s_guest.Stage() != invite::GuestStage::Idle)
            return;
        int state = RuntimeSessionState();
        if (state != 0 && !IsHostRole() && !(state == 1 && IsHostRole()))
            return;
        s_nextMembersMs = now + 500;
        auto members = s_lobby->Members();
        invite::HostOut o = s_host.OnMembers(members, state == 2, state != 0 && Connected(), now);
        if (o.log != nullptr)
            Log("coop: invite: host: %s (%s)", o.log, s_local ? std::to_string(o.peer & 0xFFFFFFFF).c_str() : Tag(o.peer).c_str());
        if (o.arm)
        {
            RuntimeSession rs;
            rs.host = true;
            rs.steam = !s_local;
            rs.peerSteamId = s_local ? 0 : o.peer;
            // The host keeps the character it controls (the old guest that hosts after a drop goes on as Billy); at
            // the title, Rebecca.
            int controlled = OwnCharacterForSession();
            rs.character = controlled == 2 ? 2 : 1;
            Log("coop: invite: host: this game plays %s (%s); the guest gets %s", rs.character == 2 ? "Billy" : "Rebecca",
                controlled != 0 ? "the character it controls" : "not in a game", rs.character == 2 ? "Rebecca" : "Billy");
            rs.port = s_local ? GetConfig().lobbyPort : 0;
            std::string self = invite::SanitizeName(s_lobby->SelfName(), "Player", 31);
            for (auto& c : self)
                if (c == ';' || c == '#' || c == '=')
                    c = '_';
            rs.name = self;
            s_peerName = NameFor(o.peer);
            if (!ArmRuntimeSession(rs))
                Log("coop: invite: host: the network didn't start");
        }
        if (o.disarm && state == 1)
            DisarmRuntimeSession(o.log != nullptr ? o.log : "the guest left"); // a live session ends in SessionEndTick
        if (o.box != Box::None)
            ShowBox(o.box, NameFor(o.peer));
    }

    // ---- The end of a live session (M19) -------------------------------------------------------------

    // Back to no session: the config, the hooks' state, the lobbies. The game itself goes on where it is (a guest
    // in the host's game plays it on alone, the host too).
    void EndLiveSession(uint64_t now, const char* why)
    {
        bool host = IsHostRole();
        uint64_t peer = s_host.Armed();
        UnfreezeGame("the session ended");
        s_freeze.reset();
        EndRuntimeSession(why);
        s_wasConnected = false;
        s_guestWaiting = false;
        if (s_box.box == Box::Joining || s_box.box == Box::HostJoining || s_box.box == Box::Waiting)
            CloseBox("the session ended");
        if (host)
        {
            s_host.OnSessionEnded(peer);
            Log("coop: invite: host: single-player again; our lobby %s stays open for a new invite",
                s_lobby != nullptr && s_lobby->Own() != 0 ? "" : "(not open yet)");
        }
        else
        {
            // The host's lobby is left; our own opens again, so this player can invite someone now.
            ApplyGuest(s_guest.OnSessionEnded(), now);
            s_lobby->SetOwnWanted(true);
            Log("coop: invite: guest: single-player again; we left the host's lobby and open our own (we can invite now)");
        }
    }

    constexpr uint64_t kJoinLoadWaitMs = 45000; // the host's join hold gives up after 90 s
    bool s_joinBackedOut;
    bool s_quitLeft; // the guest's own Quit Game ended its session (LeaveSessionAfterQuit): no "<host> left" box

    void SessionEndTick(uint64_t now)
    {
        bool live = RuntimeSessionState() == 2;
        invite::DropKind drop = invite::DropKind::None;
        if (live)
        {
            net::State st = net::GetState();
            drop = st == net::State::Connected ? invite::DropKind::None
                   : s_quitLeft                ? invite::DropKind::WeLeft
                   : net::PeerLeft()           ? invite::DropKind::Left
                   : st == net::State::TimedOut ? invite::DropKind::TimedOut
                                                 : invite::DropKind::Other;
            // Before the stop the transport still tells a leave from a timeout; after it the state is "off".
            if (s_end.GetStage() == invite::SessionEnd::Stage::Settling)
                drop = s_end.Why();
        }
        // The hand-back's reload (the players were apart) goes through the title: not settled until it is back.
        bool settled = !SyncSelfReloadBusy() && (SyncArea() != 3 || CoopSoloSettled());
        // Test session fixes (16 Dec 2026): the guest's game can't take the host's record (its title or a save screen
        // stays busy): it backs out rather than waiting for good; the host's join hold ends when the guest leaves.
        if (live && !IsHostRole() && !s_joinBackedOut && SyncLoadWaitMs() > kJoinLoadWaitMs)
        {
            s_joinBackedOut = true;
            Log("coop: join: backed out: this game's title or save screen stayed busy for %llu s: the host's game can't load here",
                static_cast<unsigned long long>(kJoinLoadWaitMs / 1000));
            net::Stop();
        }
        auto o = s_end.Update(now, live, drop, settled);
        if (o.log != nullptr)
            Log("coop: invite: %s", o.log);
        if (o.stopNetwork)
            net::Stop(); // no reconnecting: the glue's own disconnect handling runs on the next frames
        if (o.showLeft && !s_joinBackedOut)
            ShowBox(Box::Left, s_peerName);
        if (o.end)
        {
            bool backedOut = s_joinBackedOut;
            s_joinBackedOut = false;
            s_quitLeft = false;
            EndLiveSession(now, invite::SessionEnd::WhyText(s_end.Why()));
            if (backedOut)
                ShowBox(Box::Failed, s_peerName);
        }
    }

    // ---- Going live ---------------------------------------------------------------------------------

    void GoLive(uint64_t now)
    {
        if (!GoLiveRuntimeSession())
            return;
        EnsureCoopRoomHooks();
        InstallGameHooks();
        s_freeze.reset();
        s_knocks.Reset();
        s_wasConnected = false; // FreezeTick sees the connection come up next frame
        s_liveAtMs = now;
        if (IsHostRole())
        {
            int area = SyncArea();
            if (area != 3 && area != 2)
                ShowBox(Box::HostJoined, s_peerName);
        }
        else
            ApplyGuest(s_guest.OnConnected(now), now);
    }

    // ---- Steam's invite dialog ----------------------------------------------------------------------

    bool OpenInviteDialog(const char* from)
    {
        uint64_t now = NowMs();
        if (s_lastDialogMs != 0 && now - s_lastDialogMs < 1000)
            return false; // asked again within a second
        s_lastDialogMs = now;
        invite::InviteDialogContext c;
        c.commandLineSession = ExplicitSession();
        c.invitesOn = s_on && s_initDone;
        c.localLobby = s_local;
        int state = RuntimeSessionState();
        c.connected = (state == 2 && Connected()) || (state == 1 && IsHostRole());
        c.joining = s_guest.Stage() != invite::GuestStage::Idle;
        c.guest = state != 0 && !IsHostRole();
        if (s_lobby != nullptr && !s_local)
        {
            c.steamReady = s_lobby->Ready();
            c.loggedOn = c.steamReady && s_lobby->LoggedOn();
            c.ownLobby = s_lobby->Own();
            c.overlayEnabled = c.steamReady && s_lobby->OverlayEnabled();
        }
        invite::InviteDialog d = invite::CheckInviteDialog(c);
        bool called = false;
        if (d == invite::InviteDialog::Open)
        {
            Guarded([&] { called = s_lobby->OpenInviteDialog(); });
            s_dialogAskedMs = called ? now : 0;
        }
        if (d == invite::InviteDialog::Open)
            Log("coop: invite: Steam's invite dialog (%s): ActivateGameOverlayInviteDialog(our lobby %s) %s (overlay enabled, logged on)", from,
                Tag(c.ownLobby).c_str(), called ? "called" : "not called: the lobby went away");
        else
            Log("coop: invite: Steam's invite dialog (%s): %s (steam %s, logged on %d, lobby %s, overlay %d, session %d)", from,
                invite::InviteDialogWhy(d), s_local ? "local" : c.steamReady ? "up" : "not up", c.loggedOn ? 1 : 0,
                c.ownLobby != 0 ? Tag(c.ownLobby).c_str() : "none", c.overlayEnabled ? 1 : 0, state);
        // The box: what happens, or why nothing does (the overlay covers it when it opens).
        ShowBox(Box::Invite, invite::InviteDialogText(d), false, d == invite::InviteDialog::Open ? 3.0f : 5.0f);
        return called;
    }

    // Every frame: what Steam's overlay did after we asked. Players invite from Steam's friends list (Invite to
    // Play); the dialog is opened only by the bot (CoopTest 13).
    void InviteDialogTick(uint64_t now)
    {
        bool active = false;
        if (lobby::PopOverlayChange(active))
        {
            if (s_dialogAskedMs != 0)
                Log("coop: invite: the Steam overlay %s (GameOverlayActivated_t, %llu ms after we asked for the invite dialog)",
                    active ? "opened" : "closed", static_cast<unsigned long long>(now - s_dialogAskedMs));
            else
                Log("coop: invite: the Steam overlay %s (GameOverlayActivated_t)", active ? "opened" : "closed");
            s_dialogAskedMs = 0;
        }
        else if (s_dialogAskedMs != 0 && now - s_dialogAskedMs > 3000)
        {
            Log("coop: invite: no GameOverlayActivated_t within 3 s of asking for the invite dialog: the overlay didn't open (or was open already)");
            s_dialogAskedMs = 0;
        }
    }

    void UpdateDebugState()
    {
        auto& d = EnhancedDebugState;
        d.version = kDebugStateVersion;
        d.inviteStage = static_cast<int32_t>(s_guest.Stage());
        d.runtimeSession = RuntimeSessionState();
        d.frozen = s_frozen ? 1 : 0;
        d.freezeSerial = s_freeze != nullptr ? s_freeze->Serial() : 0;
        d.ownLobby = s_lobby != nullptr ? s_lobby->Own() : 0;
        d.invitesOn = s_on ? (s_lobby != nullptr && s_lobby->Own() != 0 ? 2 : 1) : 0;
        d.box = static_cast<int32_t>(s_box.box);
    }
}

namespace enhanced::coop
{
    void InvitesSetCommandLine(const std::vector<std::string>& args)
    {
        s_connectLobby = invite::ParseConnectLobby(args);
        if (s_connectLobby != 0)
            Log("coop: invite: started by an accepted invite (+connect_lobby %s)", Tag(s_connectLobby).c_str());
    }

    void InvitesInit()
    {
        s_on = InvitesWanted();
        if (!s_on)
        {
            Log("coop: invite: off (%s)", ExplicitSession() ? "a session set up by the command line" : "invites=0");
            return;
        }
        const CoopConfig& cfg = FileConfig();
        s_local = cfg.localLobby;
        if (s_local)
        {
            std::wstring dir;
            if (!cfg.lobbyDir.empty())
            {
                int n = MultiByteToWideChar(CP_UTF8, 0, cfg.lobbyDir.c_str(), -1, nullptr, 0);
                dir.resize(static_cast<size_t>(n > 0 ? n - 1 : 0));
                if (n > 1)
                    MultiByteToWideChar(CP_UTF8, 0, cfg.lobbyDir.c_str(), -1, dir.data(), n);
            }
            else
            {
                wchar_t temp[MAX_PATH];
                DWORD n = GetTempPathW(MAX_PATH, temp);
                dir = std::wstring(temp, n) + L"re0-enhanced-lobbies";
            }
            s_lobby = lobby::CreateLocalLobby(dir, cfg.name, cfg.lobbyPort, LoaderVersionText(), net::kProtocolVersion, cfg.lobbyInviteOnly);
        }
        else
            s_lobby = lobby::CreateSteamLobby(LoaderVersionText(), net::kProtocolVersion);
        bool hooked = lobby::HookGameJoinHandler();
        Log("coop: invite: on (lobby=%s%s); single-player until someone joins. The game's lobby-join handler (0x682680): %s",
            s_lobby->Kind(), cfg.invitePresence ? "" : ", invite_presence=0: no rich presence", hooked ? "replaced" : "unexpected bytes, left alone");
        s_initDone = true;
    }

    bool InvitesOn() { return s_on; }

    void InviteOnLateFrame()
    {
        uint64_t now = NowMs();
        if (s_lastFrameMs != 0 && now - s_lastFrameMs < 1000)
            s_frameMs = s_frameMs * 0.8f + static_cast<float>(now - s_lastFrameMs) * 0.2f;
        s_steadyFrames = s_lastFrameMs != 0 && now - s_lastFrameMs < 50 ? s_steadyFrames + 1 : 0;
        s_lastFrameMs = now;
        Guarded([&] { FreezeTick(now); });
        if (s_on && s_initDone)
            Guarded([&] { SessionEndTick(now); });
        Guarded([&] { InviteDialogTick(now); });
        RetryPendingBox(now);
        if (!s_on || !s_initDone)
        {
            if (SessionOn())
                UpdateDebugState();
            return;
        }
        Guarded([&] {
            s_lobby->Update(now);
            if (!s_lobby->Ready())
                return;
            if (!s_local && !s_callbackRegistered)
                s_callbackRegistered = lobby::RegisterJoinCallback();
            if (!s_local && !s_overlayCallback)
                s_overlayCallback = lobby::RegisterOverlayCallback();
            if (s_connectLobby != 0)
            {
                lobby::PushRequest({s_connectLobby, 0, "+connect_lobby"});
                s_connectLobby = 0;
            }
            lobby::Request r;
            while (lobby::PopRequest(r))
                HandleRequest(r, now);
            PollGuest(now);
            PollHost(now);
            for (size_t i = 0; i < s_leaves.size();)
                if (now >= s_leaves[i].atMs)
                {
                    s_lobby->Leave(s_leaves[i].lobby);
                    s_leaves.erase(s_leaves.begin() + static_cast<std::ptrdiff_t>(i));
                }
                else
                    i++;
            int state = RuntimeSessionState();
            // The friends list's "Invite to Play" (connect_private) while a friend can join our lobby, and
            // the knock of a friend who got it (a private lobby lets in only players with a lobby invite).
            bool joinable = invite::WantPrivateConnect(s_lobby->Own(), state == 1 || (state == 2 && Connected()),
                                                       s_guest.Stage() != invite::GuestStage::Idle, state != 0 && !IsHostRole());
            // invite_presence=0 keeps Steam's rich presence alone; a local lobby's knock is a file.
            if (FileConfig().invitePresence || s_local)
            {
                s_lobby->SetPrivateConnect(joinable);
                KnockTick(joinable, now);
                s_lobby->SetKnock(s_guest.Knocking() ? s_guest.Lobby() : 0);
            }
            if (state == 1)
            {
                // Armed: only the network runs; its state is adopted here until the session goes live.
                net::EndFrame();
                if (Connected())
                    GoLive(now);
            }
            UpdateDebugState();
        });
    }

    void InviteDebugRequest(uint64_t lobby, uint64_t friendId)
    {
        lobby::PushRequest({lobby, friendId, "bot (CoopTest 9)"});
    }

    void InviteDebugAnswer(bool yes)
    {
        if (s_knocks.Asking() != 0)
        {
            AnswerKnock(yes ? invite::KnockGate::Answer::Yes : invite::KnockGate::Answer::No, yes ? "Yes (bot)" : "No (bot)", NowMs());
            return;
        }
        if (s_guest.Stage() != invite::GuestStage::Asking)
        {
            Log("coop: invite: bot answer %s: no question is open", yes ? "Yes" : "No");
            return;
        }
        CloseBox(yes ? "Yes (bot)" : "No (bot)");
        ApplyGuest(s_guest.OnAnswer(yes, NowMs()), NowMs());
    }

    void InviteDebugFreeze(int mode)
    {
        if (mode == 1)
            FreezeGame("bot test");
        else if (mode == 0)
            UnfreezeGame("bot test");
        else
        {
            InstallFreezeHooks();
            s_roomHold = mode == 2;
            Log("coop: freeze: room hold %s (bot test)", s_roomHold ? "on" : "off");
        }
    }

    bool InviteOpenOverlay(const char* from) { return OpenInviteDialog(from); }

    void InviteShowNote(const std::string& text, float seconds) { ShowBox(Box::Note, text, false, seconds); }

    bool InviteOwnBoxOpen() { return OurBoxOpen(); }

    bool CloseLeftoverGameBox(const char* why)
    {
        auto gui = DialogGui();
        if (gui == nullptr || gui->mOpen == 0 || OurBoxOpen())
            return false;
        int group = gui->mGroup, id = gui->mId;
        Guarded([&] { ::game::gui::sDialog::m_instance->closeDialog(); });
        Log("coop: the game's box %X/%X closed: %s", group, id, why);
        return true;
    }


    void JoinHostBegin()
    {
        if (!SessionOn())
            return;
        // Open items day (16 Dec 2026): live; the host plays on during the guest's load (invite.h JoinFreeze).
        ApplyFreeze(Freeze().HostBegin(NowMs(), true));
        ShowBox(Box::HostJoining, s_peerName.empty() ? Sanitized(net::PeerName()) : s_peerName, true);
    }

    void JoinGuestLoaded()
    {
        if (SessionOn())
            ApplyFreeze(Freeze().GuestLoaded(NowMs()));
    }

    bool JoinOnMessage(uint16_t type, const std::vector<uint8_t>& payload)
    {
        auto t = static_cast<sync::SyncMessage>(type);
        if (t != sync::SyncMessage::JoinHold && t != sync::SyncMessage::JoinReady && t != sync::SyncMessage::JoinResume)
            return false;
        sync::JoinSignal m;
        if (!sync::Decode(payload, m))
        {
            Log("coop: join: message 0x%03X malformed", type);
            return true;
        }
        Guarded([&] {
            if (t == sync::SyncMessage::JoinHold)
            {
                ApplyFreeze(Freeze().OnHold(m, NowMs()));
                s_guestWaiting = false;
                if (s_box.box != Box::Joining)
                    ShowBox(Box::Joining, s_peerName, true);
            }
            else if (t == sync::SyncMessage::JoinReady)
                ApplyFreeze(Freeze().OnReady(m, net::RttMs(), NowMs()));
            else
                ApplyFreeze(Freeze().OnResume(m));
        });
        return true;
    }

    bool LeaveSessionAfterQuit()
    {
        if (!s_on || RuntimeSessionState() != 2 || IsHostRole() || !Connected())
            return false;
        s_quitLeft = true;
        Log("coop: invite: guest: Quit Game: this player leaves the session (the host plays on alone); the title is single-player");
        net::Stop(); // tells the host we leave; SessionEndTick ends the session here (our own lobby opens again)
        return true;
    }

    void OnGameExit(const char* why)
    {
        static volatile LONG s_exitDone;
        if (InterlockedExchange(&s_exitDone, 1) != 0)
            return;
        uint64_t t0 = NowMs();
        Log("shutdown: %s: co-op stops (session %s, network %s, lobby %s)", why,
            RuntimeSessionState() == 2 ? "live" : RuntimeSessionState() == 1 ? "armed" : ExplicitSession() ? "set up by the command line" : "none",
            net::StateText(), s_lobby != nullptr ? s_lobby->Kind() : "none");
        s_on = false; // InviteOnLateFrame does nothing from now on (the game may draw another frame)
        net::Stop();  // tells the other player we leave; the network thread ends here
        uint64_t t1 = NowMs();
        Guarded([] {
            if (s_lobby != nullptr)
                s_lobby->Shutdown();
        });
        Guarded([] { lobby::UnregisterCallbacks(); });
        Guarded([] { net::SteamShutdown(); });
        Log("shutdown: co-op stopped in %llu ms (network %llu ms); Steam is free to shut down", static_cast<unsigned long long>(NowMs() - t0),
            static_cast<unsigned long long>(t1 - t0));
    }

    bool JoinFrozen() { return s_freeze != nullptr && s_freeze->Frozen(); }
    bool JoinHoldPending() { return s_freeze != nullptr && s_freeze->HoldPending(); }
    bool JoinLivePending() { return s_freeze != nullptr && s_freeze->LivePending(); }
}
