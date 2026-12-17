// Co-op M6 (issue #139): the story in game. Drives story::StorySync (story_sync.h) from the game:
//   * trigger authority: the room scripts' trigger start 0x57F800 (its 3 call sites) asks
//     TriggerAuthority; a trigger the other PC runs is suppressed here and replayed when its
//     TriggerFired arrives (the replay goes through the same hook);
//   * the event barrier: the Demo_Start (op 0xE3) and PlayMovie (op 0xB7) handlers are replaced in
//     the op table; at the op's first call (thread step 0) EventBarrier says hold / run / skip, and
//     when the op finishes the end barrier holds the script at the op until both PCs are done;
//   * story splits: the partner ops (CharChange*, TraceOn/Off, SubMove, SubDelete, SubAreaCheck,
//     TraceCheck, TimeAttack*) ask SplitPolicy and do what it says instead of the single-player op;
//   * spectating: while this player's character is out of play (a new game before Billy joins in
//     tr0f T4), the controlled unit is the other player's character driven from its states
//     (coop.cpp), this PC fires no triggers of its own, and it follows the other player's room;
//   * game over: the shared death of sync_glue.cpp goes through GameOverPolicy;
//   * the TimeAttack timer (M8): the host's is the real one (TimerSync); the guest's shows it and
//     can't run out (its cond-18 trigger condition 0x5653C0 is hooked in the condition table).
// Only with role=, sync and story on (the session default; story=0 turns it off). Log prefix
// "coop: story".
//
// Threading: everything on the game thread. Story messages are queued by OnLateFrame and handled
// late in each frame (StoryOnLateFrame), so the barrier also runs while a demo or a movie plays.
//
// Game addresses (Jan 28 2025 build), see the Co-op wiki page "M6: story".

#include "../coop/clock.h"
#include "../coop/coop.h"
#include "../coop/pose_pending.h"
#include "../coop/script_walk.h"
#include "../coop/story_sync.h"
#include "../coop/transport.h"
#include "../guard.h"
#include "../hook.h"
#include "../loader.h"
#include "../log.h"
#include "game/arrange/sArrange.h"
#include "game/chara/player/sPlayer.h"
#include "game/chara/sGameChara.h"
#include "game/event/cEventCmd.h"
#include "game/flag/sFlagManager.h"
#include "game/game_info/sGameInfo.h"
#include "game/pad/sGamePad.h"
#include "game/room/sRoomControl.h"
#include "game/scene/sSceneInfo.h"
#include "game/script/sEventScript.h"
#include "game/sound/sBH0Sound.h"
#include "game/system/sGamePause.h"
#include "game/unit/sGameUnit.h"
#include "mt/sMain.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>
#include <deque>
#include <memory>
#include <vector>

namespace
{
    namespace story = enhanced::coop::story;
    namespace sync = enhanced::coop::sync;
    namespace net = enhanced::coop::net;
    namespace combat = enhanced::coop::combat;
    namespace enemy = enhanced::coop::enemy;
    using enhanced::Log;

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

    // Typed views of the script objects this file holds as raw pointers (game/).
    ::game::script::EV_CONTEXT* ThreadAt(void* p) { return static_cast<::game::script::EV_CONTEXT*>(p); }
    const ::game::script::EV_CONTEXT* ThreadAt(const void* p) { return static_cast<const ::game::script::EV_CONTEXT*>(p); }

    const enhanced::coop::GameOptions& Opt() { return enhanced::coop::GetConfig().game; }
    bool IsHost() { return enhanced::coop::GetConfig().role == net::Role::Host; }
    sync::Player Self() { return IsHost() ? sync::Player::Host : sync::Player::Guest; }
    uint8_t LocalChar() { return Opt().character == enhanced::coop::PlayerCharacter::Billy ? story::kBilly : story::kRebecca; }
    uint8_t PeerChar() { return LocalChar() == story::kBilly ? story::kRebecca : story::kBilly; }
    const char* CharName(uint8_t c) { return c == story::kBilly ? "Billy" : "Rebecca"; }

    // The co-op clock (clock.h): from the first reading in this process, not the PC's uptime.
    uint32_t NowMs() { return enhanced::coop::CoopClockMs(); }

    // --- Game ---------------------------------------------------------------------------------------


    constexpr uint32_t kPlayerPause = 0x2;

    // Room scripts. sEventScript (*0xDCBEBC): 8 script threads at +0x114, 0x88 each.
    constexpr uintptr_t kEventScriptExec = 0x57F800;    // __thiscall(sEventScript*, room, index, type) -> thread or 0, ret 0xC
    constexpr uintptr_t kEventScriptExecSites[] = {0x567F9C, 0x56818E, 0x56852B};
    // Op table: 314 x {handler cdecl(thread*) -> 0 yield / 1 next op, arg signature, name}.
    constexpr int kOpCount = ::game::script::sEventScript::kOpCount;
    constexpr int32_t kStepEndHold = 0x7E570E5D;     // ours: the script waits at a finished event op (end barrier)

    using OpFn = int(__cdecl*)(uint8_t* thread);

    ::game::chara::uPlayerBase* LocalUnit()
    {
        auto players = ::game::chara::sPlayer::m_instance;
        return players != nullptr ? players->mpControlled : nullptr;
    }
    ::game::chara::uPlayerBase* PartnerUnit()
    {
        auto players = ::game::chara::sPlayer::m_instance;
        return players != nullptr ? players->mpPartner : nullptr;
    }

    uint16_t BaseRoomOfUnit(const ::game::chara::uCharaBase* unit)
    {
        auto scene = unit != nullptr ? unit->mpScene : nullptr;
        int room = scene != nullptr ? scene->mBaseRoom : -1;
        return room >= 0 && room < sync::kRoomCount ? static_cast<uint16_t>(room) : sync::kNoRoom;
    }

    bool GetFlag(uint16_t id)
    {
        auto flags = ::game::flag::sFlagManager::m_instance;
        return flags != nullptr && sync::GetBit(reinterpret_cast<const uint8_t*>(flags->mBits), id);
    }

    void RoomCode(int room, char (&out)[16]) { enhanced::FormatRoomCode(room, out); }

    // --- State ----------------------------------------------------------------------------------------

    std::unique_ptr<story::StorySync> s_story;
    sync::Outbox s_out;
    story::StoryApply s_apply;
    // Story messages are few (events, triggers, splits): a small bound; a reliable one that does not
    // fit resets the connection (QueueBounded).
    net::Inbox s_inbox{1024, 1024 * 1024};
    uint32_t s_connection;
    bool s_syncWasActive;
    bool s_playableThisFrame;
    bool s_deferSyncInbox;
    bool s_replaying;
    uint16_t s_localRoom = sync::kNoRoom;
    uint16_t s_peerRoom = sync::kNoRoom;
    bool s_pauseSetByUs;
    bool s_wasSpectating;
    bool s_away, s_awayFollow; // this player away (coop.cpp, spectate.h Away): spectating; following the other player's doors
    bool s_peerPassiveSet;     // what the triggers were last told of the other player (PeerSpectating)
    bool s_billyWaits;         // the story's wait at the basement vent (UpdateStoryWaits): SpectateStart was called
    uint32_t s_lastWarpMs;
    story::ReplayQueue s_replayQueue;            // accepted replays waiting for their room to be playable
    std::vector<story::EventStart> s_directWaiting; // released direct playbacks waiting for a playable frame
    std::atomic<uint32_t> s_dropReplaysMs{0};    // test: drop replays for this long (from the next frame)
    uint32_t s_dropReplaysUntil;
    uint16_t s_followRoom = sync::kNoRoom;
    uint32_t s_followSinceMs;
    bool s_doorFollowed; // the other player's current door was followed already (spectating)
    char s_status[96];

    // Skip vote. The input hooks run on the game thread too, but the flags are atomics anyway.
    constexpr uint8_t kDikEscape = 0x01;
    constexpr uint8_t kDikReturn = 0x1C;
    constexpr uint32_t kSkipPressMs = 150;      // the injected Esc is held this long
    std::atomic<bool> s_escFilter{false};       // Esc is a vote now (this PC plays a synced event)
    std::atomic<bool> s_escVote{false};         // the hooks saw a new Esc press while filtering
    std::atomic<uint32_t> s_escInjectUntil{0};  // NowMs() until which Esc is held down
    std::atomic<int> s_escInjectEdges{0};       // buffered input: 2 = press + release due, 1 = release due
    // Set with s_escInjectUntil. NowMs() wraps every 49.7 days, so the time comparisons are only
    // meaningful while an injection is armed (with 0 they read "held" for half of every wrap).
    std::atomic<bool> s_escInjectArmed{false};
    std::atomic<uint8_t> s_injectKey{kDikEscape}; // the injected key: Esc, or Enter for a choice (StoryPressKey)

    // The input filters are called from the debug menu's DirectInput hooks whether co-op is on or
    // not; without a session they must leave the input alone.
    bool StoryInputSession() { return enhanced::coop::Enabled() && enhanced::coop::GetConfig().session; }
    bool s_escWasDown = false;
    // Gamepad (XInput): Start or Back during a synced event is the skip vote too (held back from the
    // game like Esc); the skip itself is still pressed as Esc on the keyboard.
    // XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_BACK. Back only gets here with menu=0: else it is the debug menu's button.
    constexpr uint16_t kPadSkipButtons = 0x0010 | 0x0020;
    uint16_t s_padWasDown[4];
    constexpr uint16_t kPadDoorCancel = 0x2000; // XINPUT_GAMEPAD_B: a together door's cancel while ready
    uint16_t s_padCancelWasDown[4];
    bool s_padCancelHeld[4];                    // the B that cancelled a door's wait, until let go
    std::atomic<bool> s_doorEscHeld{false};     // the Esc that cancelled a door's wait, until let go (kept from the game)
    int s_skipPressesLeft = 0;                  // the game ignores Esc at times (a demo's fade-in): press again
    uint32_t s_nextSkipPressMs = 0;

    // Event ops.
    OpFn s_origDemo, s_origMovie;
    story::EventEndWatch s_eventWatch; // the thread whose event op was let run
    struct EndHold
    {
        uint8_t* thread;
        int32_t opPc;
        int32_t nextPc;
    };
    std::vector<EndHold> s_endHolds;
    // Log once per hold.
    // Log once per hold; one entry per script thread (two scripts can be held at once: ch03 T2 at
    // Movie 21 and T6 at Demo 82).
    struct HoldLog
    {
        uint8_t* thread;
        int32_t pc;
        uint32_t sinceMs;
    };
    HoldLog s_holdLogs[8];
    HoldLog* FindHoldLog(uint8_t* t)
    {
        for (auto& h : s_holdLogs)
            if (h.thread == t)
                return &h;
        return nullptr;
    }
    uint32_t s_holdSinceMs;

    // Split ops: opcode -> SplitOp, original handler.
    struct SplitHookDef
    {
        int opcode;
        story::SplitOp op;
        const char* name;
    };
    constexpr SplitHookDef kSplitOps[] = {
        {0x7E, story::SplitOp::CharChange, "CharChange"},     {0x7F, story::SplitOp::CharChange, "CharChangeNC"},
        {0x80, story::SplitOp::CharChange2, "CharChange2"},   {0x83, story::SplitOp::SubAreaCheck, "SubAreaCheck"},
        {0x84, story::SplitOp::TraceOff, "TraceOff"},         {0x85, story::SplitOp::TraceOn, "TraceOn"},
        {0x86, story::SplitOp::TraceCheck, "TraceCheck"},     {0x90, story::SplitOp::TimeAttack, "TimeAttack"},
        {0x91, story::SplitOp::TimeAttackEnd, "TimeAttackEnd"}, {0x94, story::SplitOp::SubMove, "SubMove"},
        {0xCE, story::SplitOp::SubDelete, "SubDelete"},
    };
    constexpr size_t kSplitOpCount = sizeof(kSplitOps) / sizeof(kSplitOps[0]);
    OpFn s_origSplit[kSplitOpCount];

    // A pull: warp, then put the local player at the position once the room is playable. A together door's pull
    // (story::TogetherDoors) comes with the door's entry: the player goes through the same door (its animation)
    // and stays at the entry. A warp that can't start yet (a message, a menu, a door already under way) is tried
    // again on the next playable frames, for 15 s.
    struct PendingPull
    {
        bool has = false;
        uint16_t room = sync::kNoRoom;
        uint8_t entry = story::kNoEntry;
        int model = 0;
        int direction = 0;
        bool warpPending = false;
        float pos[3] = {};
        float yaw = 0;
        uint32_t sinceMs = 0;
    };
    PendingPull s_pull;

    // The together door this player actioned (story::TogetherDoors, story::DoorHandshake; Ted, 17 Dec 2026: "like
    // RE5"): it is ready there and held still ("Waiting for <name>", coop.cpp) until the other player actions the
    // same door too (then both go through) or it cancels (Esc, the pad's B, the switch-character button). A Check
    // door's own run holds at its partner check meanwhile; a Start door's trigger starts once both are ready. Only the
    // host's run goes through; the guest's copy ends and the host's door pulls it through.
    struct DoorWait
    {
        bool active = false;
        story::TogetherGate gate = story::TogetherGate::None;
        uint16_t room = sync::kNoRoom;
        uint8_t trigger = story::kNoTrigger;
        int type = 0;           // a Start door's trigger type (for the exec)
        uint32_t sinceMs = 0;
        uint32_t seenMs = 0;    // a Check door: the last frame its held op ran
        bool cancelled = false; // a Check door's held copy ends at its next call (no message)
        bool through = false;   // guest: the host takes this player through; the held copy ends at its next call
        bool go = false;        // host: both ready: a Start door's trigger starts now
    };
    DoorWait s_door;
    std::atomic<bool> s_doorCancel{false};      // a cancel press while ready (the hooks, coop.cpp's button)
    std::atomic<const char*> s_doorCancelWhy{""};
    std::atomic<bool> s_doorFilter{false};      // Esc and the pad's B are the door's cancel now (held back from the game)
    uint32_t s_doorThroughMs = 0;               // guest: the host's door takes this player (GoAck sent): held still until the pull

    void EndDoorWait(const char* why)
    {
        if (!s_door.active)
            return;
        char code[16];
        RoomCode(s_door.room, code);
        Log("coop: story: together door %s T%d: this player's wait is over after %.1f s: %s", code, s_door.trigger, (NowMs() - s_door.sinceMs) / 1000.0f, why);
        s_door = {};
    }

    void Flush();
    // This player actioned the together door (its own run; the gate shut): it is ready there. Again each frame while a
    // Check door's run holds (nothing new is sent).
    void DoorAction(story::TogetherGate gate, uint16_t room, uint8_t trigger, int type)
    {
        uint32_t now = NowMs();
        if (s_door.active && s_door.room == room && s_door.trigger == trigger)
        {
            s_door.seenMs = now;
            return;
        }
        s_door = {true, gate, room, trigger, type, now, now};
        auto& doors = s_story->Doors();
        bool otherReady = doors.Remote().At(room, trigger);
        doors.OnLocalAction(room, trigger, now, s_out);
        Flush();
        char code[16];
        RoomCode(room, code);
        Log("coop: story: together door %s T%d: this player actioned it and is ready there, held still (\"Waiting for <name>\"; %s); %s",
            code, trigger, gate == story::TogetherGate::Check ? "the script holds at its partner check" : "the trigger starts once both are ready",
            otherReady ? "the other player is ready there too: both go through" : "waiting for the other player to action it too (Esc / B cancels)");
    }

    // Esc, the pad's B or the switch-character button while ready: the wait ends (not once the go is under way).
    void CancelDoorWait(const char* why)
    {
        if (!s_door.active || s_door.cancelled || s_door.through)
            return;
        char code[16];
        RoomCode(s_door.room, code);
        if (!s_story->Doors().Cancel(s_out))
        {
            Log("coop: story: together door %s T%d: cancel (%s) not taken: both go through already", code, s_door.trigger, why);
            return;
        }
        Flush();
        if (s_door.gate == story::TogetherGate::Check)
        {
            s_door.cancelled = true;
            Log("coop: story: together door %s T%d: cancelled (%s): its script ends at the check, this player can move again", code, s_door.trigger, why);
        }
        else
            EndDoorWait(why);
    }
    bool Active() { return s_story != nullptr && s_story->Triggers().Connected(); }

    bool TimerFollows();
    story::ReloadedRuns s_reloaded; // guest: the host's runs in progress at its last record (EventOp skips their shown events)
    void ResumeAfterEnd(uint8_t* t, const char* roomCode, uint8_t trig, int32_t stopPc);

    void Flush()
    {
        for (auto& m : s_out)
            if (!(m.unreliable ? net::SendUnreliable(m.type, m.payload.data(), m.payload.size())
                               : net::SendReliable(m.type, m.payload.data(), m.payload.size())))
                Log("coop: story: send 0x%03X (%zu bytes%s) failed", m.type, m.payload.size(), m.unreliable ? ", unreliable" : "");
        s_out.clear();
    }

    const char* KindName(story::EventKind k)
    {
        switch (k)
        {
        case story::EventKind::Demo:
            return "Demo";
        case story::EventKind::Movie:
            return "Movie";
        case story::EventKind::AfterDemo:
            return "AfterDemo";
        default:
            return "EventExec";
        }
    }
    const char* RoleName(story::Role r)
    {
        switch (r)
        {
        case story::Role::Play:
            return "play";
        case story::Role::Spectate:
            return "spectate";
        case story::Role::Wait:
            return "wait";
        default:
            return "-";
        }
    }

    void LogRoles(const char* why)
    {
        auto& sp = s_story->Splits();
        Log("coop: story: roles (%s): Rebecca %s, Billy %s (split %u, ends at %u); this PC %s", why, RoleName(sp.RoleOf(story::kRebecca)),
            RoleName(sp.RoleOf(story::kBilly)), static_cast<unsigned>(sp.Current()), static_cast<unsigned>(sp.EndsAt(LocalChar())),
            sp.LocalSpectating() ? "spectates" : "plays");
    }

    // Advances a thread past its current op the way the handlers do (pc += 2 + argument bytes).
    // The size of the op at `pc` (opcode and arguments), or 0 for an unknown opcode.
    int32_t OpSize(const uint8_t* script, int32_t pc)
    {
        unsigned op = (static_cast<unsigned>(script[pc]) << 8) | script[pc + 1];
        if (op >= kOpCount)
            return 0;
        return ::game::script::cEventCmd::argSize(::game::script::sEventScript::sOps[op].mpSignature) + 2;
    }

    void AdvanceOp(uint8_t* t)
    {
        auto script = ThreadAt(t)->mpScript;
        int32_t pc = ThreadAt(t)->mPc;
        int32_t n = OpSize(script, pc);
        ThreadAt(t)->mStep = 0;
        ThreadAt(t)->mPc = pc + (n > 0 ? n : 2);
    }

    // A thread put at an op inside a subroutine (`gosub L` ... `ret`) has no return address: its
    // `ret` (0x5768A0) pops below the stack, reads the step field as the pc and runs the script from
    // its start, into the room's first trigger. tr00 T2 (split 4) plays Demo 19 in L_0168, which
    // it reaches through `gosub` at 0x109; the guest's tail of it ran tr00 T0 (`GameOver`) after
    // the door to sh1e (M7). Finds the `gosub` between the trigger's start and `pos` whose target
    // reaches `pos` without a `ret` or `exit`, and pushes its frame the way the op does (0x576850:
    // return pc at +0x3C + depth*4, depth +0x54, then +0x58 / +0x74 of the new level cleared).
    constexpr unsigned kOpExit = 0x05, kOpGosub = 0x0D, kOpRet = 0x0E;
    constexpr int kMaxCallDepth = 6;

    unsigned OpAt(const uint8_t* script, int32_t pc) { return (static_cast<unsigned>(script[pc]) << 8) | script[pc + 1]; }

    // Whether the code from `from` reaches `pos` without a `ret` or `exit`: follows jmp, the
    // conditional jumps and loops both ways (big-endian U2 targets), steps over a nested gosub.
    // dm02 T5 (split 7) reaches Movie 17 at 0x654 in its subroutine 0x2A5 only through jumps, past
    // the subroutine's own `ret` at 0x511: a straight walk missed the frame, and the guest's tail
    // of it ran dm02 T0 (Alone, Demo 63, GameOver) at the `ret` after the fall.
    constexpr unsigned kOpJmp = 0x04, kOpJe = 0x06, kOpJl = 0x07, kOpJg = 0x08, kOpLoop = 0x09, kOpLoopReg = 0x0A;
    // The walk reads the script at jump targets it decoded itself, and a wrong guess (FindCallerGosub
    // tries both byte orders) can jump anywhere below 0x10000, past the end of the buffer: a fault
    // counts as "doesn't reach" here instead of ending the caller part-way through a tail start.
    // The walk itself: story::ScriptReaches (script_walk.h).
    // The tail skips the ops before the event op, which ran only on the other PC. Their flags come
    // by the flag sync, but a TimeAttackEnd (0x91) among them must stop this PC's timer too (each PC
    // runs its own, HostTimer): tr00 T2 ends the 3:30 brake timer at 0x168, before Demo 19. With it
    // still running here, the timer's own trigger (cond 18, tr00 T0 / sh1e T0: GameOver) would end
    // the game. Scans the straight run of ops from `from` to `pos`.
    constexpr unsigned kOpTimeAttackEnd = 0x91;
    bool EndSkippedTimer(const uint8_t* script, int32_t from, int32_t pos)
    {
        for (int32_t pc = from, n = 0; pc < pos && n < 4096; n++)
        {
            int32_t size = OpSize(script, pc);
            if (size <= 0)
                return false;
            if (OpAt(script, pc) == kOpTimeAttackEnd)
            {
                ::game::script::cEventCmd::evCmd_TimeAttackEnd(nullptr);
                return true;
            }
            pc += size;
        }
        return false;
    }

    // The gosub whose subroutine reaches `pos` in a straight run, or -1. `sub`: that subroutine's start.
    // story::ScriptCallerGosub (script_walk.h): the gosubs the trigger reaches from `entry`, into its
    // subroutines, wherever they are in the file. Second PC acceptance (16 Dec 2026): only the
    // straight run from the entry to the op was read, so a subroutine before the entry had no frame:
    // tr0f T6 enters at 0x38F and plays Demo 26 in L_02A3 (gosub at 0x3A4); the guest's tail of it
    // popped below the stack at 0x33F and ran tr0f T0 (`GameOver`) as Billy joined.
    // A fault (a wrong byte-order guess read past the buffer) counts as no frame.
    int32_t FindCallerGosub(const uint8_t* script, int32_t entry, int32_t pos, int32_t& sub)
    {
        int32_t site = -1;
        sub = -1;
        if (script == nullptr)
            return -1;
        if (!enhanced::Guarded([&] { site = story::ScriptCallerGosub(script, entry, pos, sub, OpSize); }))
        {
            sub = -1;
            return -1;
        }
        return site;
    }
    // The other ops of that skipped run (M8, tr00 T2 before Demo 19/20, on the PC that didn't open the
    // panel): FlagSet 54/108, SetEffectFlag 0/1 and SetBGMFlag 40 are flags and come by the flag sync
    // (the BGM refresh with them), but only on a playable frame, after the demo; PlayerPause ends
    // with the demo anyway (EventPhaseOut clears game-state bits 0x2 / 0x4000); UpCutEndDoff and
    // sewait close and sound the panel, which only the other PC has open. The audio and the effects
    // must change when the event starts, as on the other PC, so these run here when the direct
    // playback starts: BgSePause (game-state bit 0x800; the script's BgSeContinue 1 after the door
    // clears it here too), SetBGMFlag (+ BGM refresh 0x643490) and SetEffectFlag. Absolute writes of
    // the values the other PC wrote, so they can't conflict with the flag sync.
    // BgSeContinue too: a straight run that pauses the background SE and continues it before the event op
    // (ch03 T2: BgSePause at 0x189, BgSeContinue 0 at 0x228, Movie 21 at 0x22D) left it paused on the PC that
    // played the movie directly, the spectating Billy PC, for the whole cable-car stretch (game-state 0x800).
    constexpr unsigned kPreEventOps[] = {0xF2 /* BgSePause */, 0xF3 /* BgSeContinue */, 0x2D /* SetBGMFlag */, 0x2B /* SetEffectFlag */};
    constexpr unsigned kOpParamFlagMB = 0x1F, kOpFlagParamMB = 0x20;

    // Runs kPreEventOps of the straight run [from, pos) on thread `t` (each handler reads its
    // arguments at the thread's pc). Returns how many ran. Leaves the thread's pc wherever.
    int RunPreEventOps(uint8_t* t, const uint8_t* script, int32_t from, int32_t pos)
    {
        int n = 0;
        for (int32_t pc = from, k = 0; pc < pos && k < 4096; k++)
        {
            int32_t size = OpSize(script, pc);
            if (size <= 0)
                break;
            unsigned op = OpAt(script, pc);
            for (unsigned want : kPreEventOps)
                if (op == want)
                {
                    ThreadAt(t)->mPc = pc;
                    ThreadAt(t)->mStep = 0;
                    ::game::script::sEventScript::sOps[op].mpHandler(ThreadAt(t));
                    n++;
                }
            pc += size;
        }
        return n;
    }

    // FlagParamMB n (0x20, 0x5772F0) saves flags into the script manager's param slot n (+0x34 +
    // n*2); ParamFlagMB n (0x1F, 0x577220) writes them back. tr00 T2 saves flags 354/355 before the
    // up-cut and puts them back after it. A tail that skipped the save would write back a slot this PC
    // never filled: those ParamFlagMB are skipped (the other PC's write comes by the flag sync).
    // Returns the bit mask of the slots saved in [from, pos).
    uint32_t SkippedParamSlots(const uint8_t* script, int32_t from, int32_t pos)
    {
        uint32_t mask = 0;
        for (int32_t pc = from, k = 0; pc < pos && k < 4096; k++)
        {
            int32_t size = OpSize(script, pc);
            if (size <= 0)
                break;
            if (OpAt(script, pc) == kOpFlagParamMB && size >= 4)
            {
                unsigned slot = (static_cast<unsigned>(script[pc + 2]) << 8) | script[pc + 3];
                if (slot < 32)
                    mask |= 1u << slot;
            }
            pc += size;
        }
        return mask;
    }

    // Pushes the frames of every gosub on the way from the trigger's entry to `pos`, outermost first
    // (M8: sh0e T10 plays Demo 31 two levels down, gosub 0x429 -> L_0479, gosub 0x493 -> L_04CA; with
    // only the inner frame the second ret popped below the stack and the tail ran T0: Alone, Demo 63,
    // GameOver). Returns the innermost gosub's pc, or -1. `sub`: the innermost subroutine's start;
    // `frames`: how many were pushed.
    int32_t PushCallerFrame(uint8_t* t, int32_t entry, int32_t pos, int32_t& sub, int& frames)
    {
        auto script = ThreadAt(t)->mpScript;
        int32_t chain[kMaxCallDepth];
        int n = 0;
        int32_t target = pos, innerSub = -1;
        while (n < kMaxCallDepth)
        {
            int32_t s2 = -1;
            int32_t site = FindCallerGosub(script, entry, target, s2);
            if (site < 0)
                break;
            if (n == 0)
                innerSub = s2;
            chain[n++] = site;
            target = site; // that gosub may itself be inside a subroutine
        }
        frames = 0;
        int32_t depth = ThreadAt(t)->mCallDepth;
        if (n == 0 || depth < 0 || depth + n > kMaxCallDepth)
            return -1;
        for (int i = n - 1; i >= 0; i--)
        {
            ThreadAt(t)->mCallPc[depth] = chain[i];
            depth++;
            ThreadAt(t)->mCallDepth = depth;
            ThreadAt(t)->mCallA[depth] = 0;
            ThreadAt(t)->mCallB[depth] = 0xFFFF;
        }
        frames = n;
        sub = innerSub;
        return chain[0];
    }

    // The trigger a script thread runs, if it is one of the 8 trigger threads.
    bool ThreadTrigger(const uint8_t* t, uint16_t& room, uint8_t& index)
    {
        auto trig = ::game::script::sEventScript::m_instance;
        room = sync::kNoRoom;
        index = story::kNoTrigger;
        auto threads = trig != nullptr ? reinterpret_cast<const uint8_t*>(trig->mThreads) : nullptr;
        constexpr size_t kThreadSize = sizeof(::game::script::EV_CONTEXT);
        if (trig == nullptr || t < threads || t >= threads + ::game::script::sEventScript::kThreadCount * kThreadSize || (t - threads) % kThreadSize != 0)
            return false;
        int32_t r = ThreadAt(t)->mRoom;
        int16_t i = ThreadAt(t)->mTrigger;
        if (r >= 0 && r < sync::kRoomCount)
            room = static_cast<uint16_t>(r);
        if (i >= 0 && i < 0xFF)
            index = static_cast<uint8_t>(i);
        return true;
    }

    // Event op number per trigger thread run (EventStart.ordinal): reset when 0x57F800 starts the
    // thread, counted when the thread reaches an event op at a new pc.
    struct ThreadOrdinal
    {
        uint8_t* thread;
        int32_t lastPc;
        uint8_t count;
    };
    ThreadOrdinal s_ordinals[8];

    ThreadOrdinal* OrdinalOf(uint8_t* t)
    {
        auto trig = ::game::script::sEventScript::m_instance;
        auto threads = trig != nullptr ? reinterpret_cast<const uint8_t*>(trig->mThreads) : nullptr;
        constexpr size_t kThreadSize = sizeof(::game::script::EV_CONTEXT);
        if (trig == nullptr || t < threads || t >= threads + ::game::script::sEventScript::kThreadCount * kThreadSize)
            return nullptr;
        ThreadOrdinal& o = s_ordinals[(t - threads) / kThreadSize];
        if (o.thread != t)
            o = {t, -1, 0};
        return &o;
    }

    void ForgetSwapped(uint8_t* t);
    void ForgetTail(uint8_t* t);

    void ResetOrdinal(uint32_t thread, uint8_t count = 0)
    {
        // Nor does a tail this slot ran before (the slot check only compares room and index, and an
        // auto trigger restarts in the same slot).
        ForgetTail(reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(thread)));
        // A new run of a trigger in this slot: a character change the last run skipped no longer
        // counts (M8: dm05 T10 restarts every frame; its skipped CharChangeNC turned every later
        // run's PlayerCheck around).
        ForgetSwapped(reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(thread)));
        if (auto o = OrdinalOf(reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(thread))))
        {
            o->lastPc = -1;
            o->count = count;
        }
    }

    // --- Trigger start (0x57F800) ----------------------------------------------------------------------

    struct SuppressLog
    {
        uint16_t room;
        uint8_t index;
        uint32_t ms;
    };
    std::vector<SuppressLog> s_suppressLogs;

    // A new start of a trigger in a thread slot is this PC's own run until the glue notes it as a copy
    // (a replay notes it after the call, a tail starts without the hook). The slot keeps its record
    // otherwise: the same trigger started again in the same slot by this PC (tr0f T1, the stairs,
    // restarts every frame while its zone holds) still counted as the other player's replay, and its
    // door was skipped (M15).
    void ForgetCopy(uint32_t thread);

    // A PartnerOnly trigger while connected in a session whose story isn't on yet: suppressed as the story
    // suppresses it. An invite host given back its own character as the guest joins (the split 3 re-form) swaps
    // two frames before StartStory; tr00 T4, a per-frame script that poses the waiting partner by the brake panel
    // (ChPosSet), then ran on the given-up Billy before the join's record was captured, and the joiner came back
    // next to Rebecca, not where his player had left him. A resync's restart has the same gap.
    bool PartnerOnlyBeforeStory(::game::script::sEventScript* trig, int room, int index, int type)
    {
        if (!Opt().story || !enhanced::coop::GetConfig().session || net::GetState() != net::State::Connected)
            return false;
        if (room < 0 || room >= sync::kRoomCount || index < 0 || index >= 0xFF || type < 0 || type >= story::kTriggerTypeCount)
            return false;
        auto rec = trig->getTrigInfo(room, index);
        uint32_t subject = rec != nullptr ? rec->mSubject : 0;
        if (story::BuiltInTriggerClass(static_cast<uint16_t>(room), static_cast<uint8_t>(index), static_cast<uint8_t>(type), subject) !=
                story::TriggerClass::PartnerOnly ||
            trig->running(room, index) != nullptr)
            return false;
        static uint32_t s_lastLog = 0;
        uint32_t now = NowMs();
        if (s_lastLog == 0 || now - s_lastLog >= 10000)
        {
            s_lastLog = now;
            char code[16];
            RoomCode(room, code);
            Log("coop: story: trigger %s T%d (type %d, PartnerOnly) suppressed here: connected, the story not on yet (it only moves "
                "the partner, here the other player)",
                code, index, type);
        }
        return true;
    }

    uint32_t __fastcall Hook_EventScriptExec(::game::script::sEventScript* trig, void* /*edx*/, int room, int index, int type)
    {
        auto orig = [trig](int room, int index, int type) { return trig->exec(room, index, type); };
        if (!Active() || room < 0 || room >= sync::kRoomCount || index < 0 || index >= 0xFF || type < 0 || type >= story::kTriggerTypeCount)
        {
            if (PartnerOnlyBeforeStory(trig, room, index, type))
                return 0;
            uint32_t r = orig(room, index, type);
            ResetOrdinal(r);
            ForgetCopy(r);
            return r;
        }
        // Already running: the original does nothing (0x57F840), and it is no new start.
        if (trig->running(room, index) != nullptr)
            return orig(room, index, type);
        // A together door that starts only once both players actioned it (TogetherGate::Start: tr01 T1 fades to black
        // first): this player is ready at the door instead, and the host starts the trigger once both are.
        if (!s_replaying)
            if (const story::TogetherDoor* d = story::FindTogetherDoor(static_cast<uint16_t>(room), static_cast<uint8_t>(index));
                d != nullptr && d->gate == story::TogetherGate::Start &&
                !s_story->Splits().TogetherGateOpen(static_cast<uint16_t>(room), static_cast<uint8_t>(index)))
            {
                DoorAction(story::TogetherGate::Start, static_cast<uint16_t>(room), static_cast<uint8_t>(index), type);
                return 0;
            }
        uint32_t subject = 0, p1 = 0;
        if (auto rec = trig->getTrigInfo(room, index))
        {
            p1 = rec->mParam1;
            subject = rec->mSubject;
        }
        uint32_t now = NowMs();
        auto& ta = s_story->Triggers();
        story::TriggerClass cls = ta.Classify(static_cast<uint16_t>(room), static_cast<uint8_t>(index), static_cast<uint8_t>(type), subject);
        bool waitsForFall = story::WaitsForRebeccaOut(static_cast<uint8_t>(type), p1, subject) && LocalChar() == story::kBilly &&
                            s_story->Splits().RoleOf(story::kRebecca) != story::Role::Spectate;
        auto d = waitsForFall ? story::TriggerDecision::Suppress
                              : ta.OnLocalTrigger(static_cast<uint16_t>(room), static_cast<uint8_t>(index), static_cast<uint8_t>(type), subject, now, s_out);
        char code[16];
        RoomCode(room, code);
        static const char* const kClass[] = {"Local", "Action", "PlayerAuto", "RoomAuto", "PartnerOnly"};
        const char* clsName = static_cast<unsigned>(cls) < 5 ? kClass[static_cast<int>(cls)] : "?";
        if (d == story::TriggerDecision::Suppress)
        {
            bool log = true;
            for (auto& l : s_suppressLogs)
                if (l.room == room && l.index == index)
                {
                    log = now - l.ms >= 10000;
                    if (log)
                        l.ms = now;
                }
            if (log)
            {
                if (s_suppressLogs.size() > 32)
                    s_suppressLogs.erase(s_suppressLogs.begin());
                s_suppressLogs.push_back({static_cast<uint16_t>(room), static_cast<uint8_t>(index), now});
                Log("coop: story: trigger %s T%d (type %d, %s, subject 0x%X) suppressed here: %s", code, index, type, clsName, subject,
                    waitsForFall ? "Billy's run after Rebecca's fall starts once her player spectates"
                    : cls == story::TriggerClass::PartnerOnly ? "it only moves the AI partner, here the other player"
                    : ta.Passive()                          ? "this player spectates"
                                                            : "the room owner or the other player runs it");
            }
            return 0;
        }
        uint32_t r = orig(room, index, type);
        ResetOrdinal(r);
        ForgetCopy(r);
        if (d == story::TriggerDecision::RunAndBroadcast)
            Log("coop: story: trigger %s T%d (type %d, %s, subject 0x%X) runs here; sent to the other player", code, index, type, clsName,
                subject);
        else if (s_replaying)
            Log("coop: story: trigger %s T%d (type %d, %s) replayed from the other player (thread %s)", code, index, type, clsName,
                r != 0 ? "started" : "not started");
        Flush();
        return r;
    }

    // --- Event ops (Demo_Start / PlayMovie) ------------------------------------------------------------

    uint32_t EventId(uint8_t* t, story::EventKind kind)
    {
        uint32_t a = 0, b = 0;
        ::game::script::cEventCmd::argLoad(ThreadAt(t), &a, &b);
        // Demo_Start: S2 demo id. PlayMovie: U2 movie id, U1 flag.
        return kind == story::EventKind::Demo ? static_cast<uint32_t>(static_cast<int16_t>(a & 0xFFFF)) & 0xFFFF : (a & 0xFFFF);
    }

    void SetPause(bool on)
    {
        auto gs = ::game::game_info::sGameInfo::m_instance;
        if (gs == nullptr)
            return;
        uint32_t f = gs->mFlags;
        if (on && !(f & kPlayerPause))
        {
            gs->mFlags = f | kPlayerPause;
            s_pauseSetByUs = true;
        }
        else if (!on && s_pauseSetByUs)
        {
            gs->mFlags = f & ~kPlayerPause;
            s_pauseSetByUs = false;
        }
    }

    void NoteEventOpEnd(uint8_t* t, story::EventKind kind, uint32_t now);

    int EventOp(uint8_t* t, story::EventKind kind, OpFn orig)
    {
        if (t == nullptr)
            return orig(t);
        int32_t step = ThreadAt(t)->mStep;
        if (step == kStepEndHold)
        {
            // End barrier: the op finished here; wait at it until the other PC finished too.
            for (size_t i = 0; i < s_endHolds.size(); i++)
            {
                if (s_endHolds[i].thread != t)
                    continue;
                if (s_endHolds[i].opPc != ThreadAt(t)->mPc)
                {
                    // Left by a thread that died held (game over, room change); its slot runs another script now.
                    s_endHolds.erase(s_endHolds.begin() + static_cast<std::ptrdiff_t>(i));
                    i--;
                    continue;
                }
                if (Active() && s_story->Barrier().Stage() == story::BarrierStage::WaitEnd)
                    return 0;
                ThreadAt(t)->mPc = s_endHolds[i].nextPc;
                ThreadAt(t)->mStep = 0;
                Log("coop: story: %s end released after %u ms; the script goes on", KindName(kind), NowMs() - s_holdSinceMs);
                s_endHolds.erase(s_endHolds.begin() + i);
                return 0;
            }
            ThreadAt(t)->mStep = 0; // a hold we don't know (reset): run the op again
        }
        // Guest, after loading the host's record: an event the host's run of this trigger had shown already
        // (RunsInProgress). Before the story session is on too: the load starts the room's triggers first.
        if (step == 0 && !s_reloaded.Empty())
        {
            uint16_t trigRoom = sync::kNoRoom;
            uint8_t trigIndex = story::kNoTrigger;
            auto o = OrdinalOf(t);
            if (o != nullptr && ThreadTrigger(t, trigRoom, trigIndex) && trigIndex != story::kNoTrigger)
            {
                int32_t at = ThreadAt(t)->mPc;
                char code[16];
                RoomCode(trigRoom, code);
                story::ReloadedRuns::Jump j;
                if (at >= 0 && s_reloaded.TakeJump(trigRoom, trigIndex, static_cast<uint32_t>(at), ThreadAt(t)->mCallDepth, NowMs(), j) &&
                    OpSize(ThreadAt(t)->mpScript, static_cast<int32_t>(j.pc)) > 0)
                {
                    // Where the host's thread is: the ops in between ran there before the record (this event,
                    // Demo_EntryPos putting the players at the start, the timer); only the ones that undo a pause
                    // or a fade run here.
                    uint32_t id = EventId(t, kind);
                    ResumeAfterEnd(t, code, trigIndex, static_cast<int32_t>(j.pc));
                    ThreadAt(t)->mPc = static_cast<int32_t>(j.pc);
                    ThreadAt(t)->mStep = 0;
                    o->count = j.events;
                    o->lastPc = j.countedAt;
                    Log("coop: story: %s %u in %s T%d @0x%X not played: this run goes on at 0x%X, where the host's run was when it captured "
                        "the record this PC loaded (%u event(s) in)",
                        KindName(kind), id, code, trigIndex, at, j.pc, j.events);
                    return 1;
                }
                if (o->lastPc != at && o->count < 0xFF)
                {
                    o->count++;
                    o->lastPc = at;
                }
                if (s_reloaded.Skip(trigRoom, trigIndex, o->count, NowMs()))
                {
                    Log("coop: story: %s %u in %s T%d @0x%X skipped here: the host's run of the trigger showed it before the record this PC "
                        "loaded (event %u of the run)",
                        KindName(kind), EventId(t, kind), code, trigIndex, at, o->count);
                    AdvanceOp(t);
                    return 1;
                }
            }
        }
        if (!Active())
            return orig(t);
        auto gs = ::game::game_info::sGameInfo::m_instance;
        if (gs != nullptr && gs->mEventSkip != 0)
        {
            int r = orig(t); // the game's event skip fast-forwards the script: let it
            NoteEventOpEnd(t, kind, NowMs());
            return r;
        }
        int32_t pc = ThreadAt(t)->mPc;
        uint32_t now = NowMs();
        if (step == 0)
        {
            story::LocalOp op;
            op.kind = kind;
            op.id = EventId(t, kind);
            op.room = s_localRoom;
            op.scriptPos = static_cast<uint32_t>(pc);
            ThreadTrigger(t, op.triggerRoom, op.triggerIndex);
            if (auto o = OrdinalOf(t))
            {
                if (o->lastPc != pc && o->count < 0xFF)
                {
                    o->count++;
                    o->lastPc = pc;
                }
                op.ordinal = o->count;
            }
            // The event belongs to the script's room (a thread can outlive a room change by a frame
            // or two); both PCs must build the same key.
            if (op.triggerRoom != sync::kNoRoom)
                op.room = op.triggerRoom;
            if (auto local = LocalUnit())
            {
                for (int i = 0; i < 3; i++)
                    op.pos[i] = local->mPos[i];
                float qy = local->mQuat[1], qw = local->mQuat[3];
                op.yaw = 2.0f * std::atan2(qy, qw);
            }
            auto d = s_story->Barrier().OnLocalOp(op, now, s_out);
            Flush();
            char code[16], trig[16];
            RoomCode(op.room, code);
            RoomCode(op.triggerRoom, trig);
            if (d == story::OpDecision::Hold)
            {
                HoldLog* h = FindHoldLog(t);
                if (h == nullptr || h->pc != pc)
                {
                    if (h == nullptr)
                        h = FindHoldLog(nullptr);
                    if (h == nullptr)
                        h = &s_holdLogs[0];
                    *h = {t, pc, now};
                    s_holdSinceMs = now;
                    Log("coop: story: %s %u in %s (script %s T%d @0x%X) held: waiting for the other player (serial %u)", KindName(kind), op.id,
                        code, trig, op.triggerIndex == story::kNoTrigger ? -1 : op.triggerIndex, pc, s_story->Barrier().Serial());
                }
                return 0;
            }
            if (d == story::OpDecision::SkipOp)
            {
                Log("coop: story: %s %u in %s @0x%X skipped here (already shown or missed)", KindName(kind), op.id, code, pc);
                AdvanceOp(t);
                return 1;
            }
            HoldLog* h = FindHoldLog(t);
            Log("coop: story: %s %u in %s @0x%X runs (serial %u, held %u ms)", KindName(kind), op.id, code, pc, s_story->Barrier().Serial(),
                h != nullptr && h->pc == pc ? now - h->sinceMs : 0u);
            if (h != nullptr)
                *h = {nullptr, -1, 0};
            if (s_story->Barrier().Stage() != story::BarrierStage::Idle)
                s_eventWatch.Start(t, ThreadAt(t)->mpScript, pc, s_story->Barrier().Serial());
        }
        int r = orig(t);
        NoteEventOpEnd(t, kind, now);
        return r;
    }

    // After the event op ran on `t`: when it moved the pc on, the event is over here; the thread waits at the op for
    // the other PC (end barrier).
    void NoteEventOpEnd(uint8_t* t, story::EventKind kind, uint32_t now)
    {
        if (t != s_eventWatch.thread || ThreadAt(t)->mPc == s_eventWatch.pc || !Active())
            return;
        int32_t at = s_eventWatch.pc;
        bool same = s_eventWatch.serial == s_story->Barrier().Serial();
        s_eventWatch.Clear();
        if (!same)
            return; // the barrier is on another event now
        int32_t next = ThreadAt(t)->mPc;
        if (s_story->Barrier().OnLocalEnd(now, s_out))
        {
            s_endHolds.push_back({t, at, next});
            ThreadAt(t)->mPc = at;
            ThreadAt(t)->mStep = kStepEndHold;
            s_holdSinceMs = now;
            Log("coop: story: %s finished here; waiting for the other player (end barrier)", KindName(kind));
        }
        else
            Log("coop: story: %s finished here", KindName(kind));
        Flush();
    }

    // Review ST2: the thread the event plays on stopped, or left the op without the hook seeing it (EventEndWatch).
    void WatchEventThread(uint32_t now)
    {
        if (!s_eventWatch.Watching())
            return;
        auto th = ThreadAt(s_eventWatch.thread);
        if (!s_eventWatch.Ended(th->mActive != 0, th->mpScript, th->mPc))
            return;
        bool same = s_eventWatch.serial == s_story->Barrier().Serial() && s_story->Barrier().Stage() == story::BarrierStage::Playing;
        s_eventWatch.Clear();
        if (!same)
            return;
        bool hold = s_story->Barrier().OnLocalEnd(now, s_out);
        s_holdSinceMs = now;
        Log("coop: story: event %u ended here without its op finishing (its script thread %s)%s", s_story->Barrier().Serial(),
            th->mActive == 0 ? "stopped" : "left the op", hold ? "; waiting for the other player (end barrier)" : "");
        Flush();
    }

    int __cdecl Hook_DemoStart(uint8_t* t) { return EventOp(t, story::EventKind::Demo, s_origDemo); }
    int __cdecl Hook_PlayMovie(uint8_t* t) { return EventOp(t, story::EventKind::Movie, s_origMovie); }

    // Direct playback: this PC has no script at the op (it missed the trigger, and a late start of
    // the trigger would see the flags the other PC's run already set and take another branch). The
    // original handler runs on a private thread whose script is just that op (big-endian opcode and
    // arguments, as 0x57CCC0 reads them), every frame until it advances its pc, like a script would.
    struct DirectPlay
    {
        alignas(4) uint8_t thread[0x88] = {};
        bool active = false;
        story::EventKind kind = story::EventKind::Demo;
        uint32_t id = 0;
        uint32_t startMs = 0;
        uint16_t triggerRoom = sync::kNoRoom; // the script the event op is in (EventStart)
        uint8_t triggerIndex = story::kNoTrigger;
        uint32_t scriptPos = 0;
        uint8_t ordinal = 0;
        uint8_t script[8] = {};
        bool orphan = false; // review ST3: the story session ended during the playback; it only finishes (DropStory)
    };
    DirectPlay s_direct;

    // Before a direct playback: kPreEventOps of the other PC's skipped run, on a short-lived copy of
    // the trigger's thread (started and freed again, as StartDirectTail does with a mismatch).
    void RunPreEventOpsHere(const story::EventStart& e)
    {
        auto trig = ::game::script::sEventScript::m_instance;
        if (trig == nullptr || e.triggerRoom == sync::kNoRoom || e.triggerIndex == story::kNoTrigger || e.triggerRoom != s_localRoom ||
            trig->running(e.triggerRoom, e.triggerIndex) != nullptr)
            return;
        int type = 0;
        if (auto rec = trig->getTrigInfo(e.triggerRoom, e.triggerIndex))
            type = static_cast<int32_t>(rec->mType);
        auto t = reinterpret_cast<uint8_t*>(
            static_cast<uintptr_t>(trig->exec(e.triggerRoom, e.triggerIndex, type)));
        if (t == nullptr)
            return;
        auto script = ThreadAt(t)->mpScript;
        int32_t entry = ThreadAt(t)->mPc, pos = static_cast<int32_t>(e.scriptPos), sub = -1;
        uint8_t want = e.kind == story::EventKind::Demo ? 0xE3 : 0xB7;
        int n = 0;
        if (script != nullptr && script[pos] == 0x00 && script[pos + 1] == want)
        {
            int32_t from = FindCallerGosub(script, entry, pos, sub) >= 0 ? sub : entry;
            n = RunPreEventOps(t, script, from, pos);
        }
        ThreadAt(t)->mActive = 0; // free the thread again
        if (n > 0)
        {
            char code[16];
            RoomCode(e.triggerRoom, code);
            Log("coop: story: before the direct %s %u: %d of the other PC's ops before it ran here too (BGM, background SE, effect flags) "
                "from %s T%d",
                KindName(e.kind), e.id, n, code, e.triggerIndex);
        }
    }

    void StartDirect(const story::EventStart& e, uint32_t now)
    {
        s_direct = DirectPlay{};
        s_direct.kind = e.kind;
        s_direct.id = e.id;
        s_direct.startMs = now;
        s_direct.triggerRoom = e.triggerRoom;
        s_direct.triggerIndex = e.triggerIndex;
        s_direct.scriptPos = e.scriptPos;
        s_direct.ordinal = e.ordinal;
        uint8_t op = e.kind == story::EventKind::Demo ? 0xE3 : 0xB7;
        uint8_t script[] = {0x00, op, static_cast<uint8_t>(e.id >> 8), static_cast<uint8_t>(e.id), 0x00, 0x00, 0x00, 0x00};
        std::memcpy(s_direct.script, script, sizeof(script));
        s_direct.thread[0] = 1;
        // A Watch event (story::TogetherEventOf) from another room: played in this player's own room, which stays.
        bool afar = e.room != s_localRoom && s_localRoom != sync::kNoRoom;
        ThreadAt(s_direct.thread)->mRoom = afar ? s_localRoom : e.room;
        ThreadAt(s_direct.thread)->mpScript = reinterpret_cast<uint8_t*>(s_direct.script);
        ThreadAt(s_direct.thread)->mPc = 0;
        ThreadAt(s_direct.thread)->mTrigger = -1;
        s_direct.active = true;
        char code[16];
        RoomCode(e.room, code);
        if (afar)
        {
            char here[16];
            RoomCode(s_localRoom, here);
            Log("coop: story: %s %u in %s plays here directly, in %s (the story both players see; this player stays where it is)",
                KindName(e.kind), e.id, code, here);
        }
        else
            Log("coop: story: %s %u in %s plays here directly (no script at the op on this PC)", KindName(e.kind), e.id, code);
        RunPreEventOpsHere(e);
    }

    // After a direct playback: the rest of the event's script (what follows the op) still has to
    // run here. tr08 T11 equips Billy (PlayerEquip), places the players and sets flags after
    // Demo_Start 2; without them a PC warped into tr08 during the demo asserted later at
    // ResourcePtr.h:181 (0x50DFFB). The trigger's thread is started on this PC's room script and
    // put at the op; it waits there for the end barrier (the step marker, as a held script does)
    // and then goes on past the op. It is a replay: its item ops are skipped.
    void NoteReplayThread(uint8_t* t, uint16_t room, uint8_t index);
    void NoteTailParamSlots(uint8_t* t, uint16_t room, uint8_t index, uint32_t slots);
    void NoteTailRunner(uint8_t* t, uint16_t room, uint8_t index, uint8_t runner, bool tail = true);

    void StartDirectTail(bool hold)
    {
        if (s_story == nullptr)
            return; // review ST3: the session ended during the playback (RunDirect skips the tail then too)
        char code[16];
        RoomCode(s_direct.triggerRoom, code);
        auto trig = ::game::script::sEventScript::m_instance;
        if (trig == nullptr || s_direct.triggerRoom == sync::kNoRoom || s_direct.triggerIndex == story::kNoTrigger)
            return;
        if (s_direct.triggerRoom != s_localRoom)
        {
            Log("coop: story: rest of %s T%d not run here: this player is in another room now", code, s_direct.triggerIndex);
            return;
        }
        if (trig->running(s_direct.triggerRoom, s_direct.triggerIndex) != nullptr)
        {
            Log("coop: story: rest of %s T%d not run here: the trigger is already running", code, s_direct.triggerIndex);
            return;
        }
        int type = 0;
        if (auto rec = trig->getTrigInfo(s_direct.triggerRoom, s_direct.triggerIndex))
            type = static_cast<int32_t>(rec->mType);
        auto t = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(
            trig->exec(s_direct.triggerRoom, s_direct.triggerIndex, type)));
        if (t == nullptr)
        {
            Log("coop: story: rest of %s T%d not run here: no free script thread", code, s_direct.triggerIndex);
            return;
        }
        auto script = ThreadAt(t)->mpScript;
        int32_t pos = static_cast<int32_t>(s_direct.scriptPos);
        uint8_t want = s_direct.kind == story::EventKind::Demo ? 0xE3 : 0xB7;
        if (script == nullptr || script[pos] != 0x00 || script[pos + 1] != want)
        {
            ThreadAt(t)->mActive = 0; // not the op we played: free the thread again
            Log("coop: story: rest of %s T%d not run here: no %s op at 0x%X in this PC's script", code, s_direct.triggerIndex,
                KindName(s_direct.kind), pos);
            return;
        }
        NoteReplayThread(t, s_direct.triggerRoom, s_direct.triggerIndex);
        ForgetSwapped(t);
        // The other player's answers for this trigger that came before the event started here are for ops before it, which
        // this rest doesn't run (pl14 T4: its Sub_GetResult took the mes choice's 1 and ran on to Demo 114, whose wait closed
        // the presser's item screen with Esc: the item wasn't taken). They come before the event on the ordered channel.
        if (size_t stale = s_story->Choices().DropBefore(s_direct.triggerRoom, s_direct.triggerIndex, s_direct.startMs))
            Log("coop: story: rest of %s T%d: %zu answer(s) of the other player's run from before the event dropped", code, s_direct.triggerIndex, stale);
        NoteTailRunner(t, s_direct.triggerRoom, s_direct.triggerIndex, LocalChar() == story::kBilly ? story::kRebecca : story::kBilly);
        if (auto o = OrdinalOf(t))
            *o = {t, pos, s_direct.ordinal}; // the played op counts: the next event op is the following number
        int32_t entry = ThreadAt(t)->mPc, sub = -1;
        if (uint32_t slots = SkippedParamSlots(script, entry, pos))
            NoteTailParamSlots(t, s_direct.triggerRoom, s_direct.triggerIndex, slots);
        int frames = 0;
        int32_t caller = PushCallerFrame(t, entry, pos, sub, frames);
        if (caller >= 0)
            Log("coop: story: rest of %s T%d: the op is in a subroutine; its ret goes back to the gosub at 0x%X (%d frame%s)", code,
                s_direct.triggerIndex, caller, frames, frames == 1 ? "" : "s");
        // Open items day (16 Dec 2026): on the host with the timer sync connected, the guest's run sent its
        // TimeAttackEnd as a TimerOp when it ran it, before this playback; the straight-run read (which also
        // reads a branch the guest didn't take) would end the real timer by mistake. The guest still reads it:
        // a wrong stop there is undone by the host's next state after kReplayGraceMs.
        bool timerByOp = IsHost() && s_story->Timer().Connected();
        if (!timerByOp && EndSkippedTimer(script, caller >= 0 ? sub : entry, pos))
        {
            if (TimerFollows())
                s_story->Timer().OnLocalReplayOp(NowMs());
            Log("coop: story: rest of %s T%d: the other PC's run ended the timer before the op (TimeAttackEnd); ended here too", code,
                s_direct.triggerIndex);
        }
        ThreadAt(t)->mPc = pos;
        AdvanceOp(t);
        int32_t next = ThreadAt(t)->mPc;
        if (hold)
        {
            ThreadAt(t)->mPc = pos;
            ThreadAt(t)->mStep = kStepEndHold;
            s_endHolds.push_back({t, pos, next});
        }
        Log("coop: story: rest of %s T%d runs here from 0x%X (after the directly played %s %u)%s", code, s_direct.triggerIndex, next,
            KindName(s_direct.kind), s_direct.id, hold ? ", after the end barrier" : "");
    }

    void RunDirect(uint32_t now)
    {
        // Like a script thread: only while the room phase is Main (the handler requests the demo or
        // movie phase and finishes after it, the way a held script resumes).
        if (s_direct.active && s_direct.orphan && enhanced::coop::SyncArea() != 3)
        {
            s_direct.active = false; // review ST3: that game is over; its playback must not start in the next one
            Log("coop: story: direct %s %u dropped: the game it played in is over", KindName(s_direct.kind), s_direct.id);
        }
        if (!s_direct.active || !s_playableThisFrame)
            return;
        OpFn f = s_direct.kind == story::EventKind::Demo ? s_origDemo : s_origMovie;
        f(s_direct.thread);
        if (ThreadAt(s_direct.thread)->mPc == 0 && now - s_direct.startMs < 300000)
            return;
        s_direct.active = false;
        if (s_direct.orphan)
        {
            // Review ST3: the session ended (or restarted) during the playback: its barrier and the rest of the trigger
            // belonged to that session. exec'ing the trigger here started it from the beginning.
            Log("coop: story: direct %s %u finished after %u ms, after the story session it played for ended: the rest of the "
                "script doesn't run here",
                KindName(s_direct.kind), s_direct.id, now - s_direct.startMs);
            return;
        }
        bool hold = Active() && s_story->Barrier().OnLocalEnd(now, s_out);
        s_holdSinceMs = now;
        Log("coop: story: direct %s %u finished after %u ms%s", KindName(s_direct.kind), s_direct.id, now - s_direct.startMs,
            hold ? "; waiting for the other player (end barrier)" : "");
        StartDirectTail(hold);
        Flush();
    }

    // --- Replayed scripts: item ops ---------------------------------------------------------------------
    // A replay is this PC's copy of the other player's run. Ops that change a bag or the floor
    // (shared state) only count on the PC that ran the trigger: the copy skips them, and the result
    // arrives by the state sync. Without this tr0f T6's "item_get 32, 30" gave the ammo twice.
    struct ReplayThread
    {
        uint8_t* thread;
        uint16_t room;
        uint8_t index;
    };
    std::vector<ReplayThread> s_replayThreads;

    void NoteReplayThread(uint8_t* t, uint16_t room, uint8_t index)
    {
        if (t == nullptr)
            return;
        for (auto& r : s_replayThreads)
            if (r.thread == t)
            {
                r.room = room;
                r.index = index;
                return;
            }
        s_replayThreads.push_back({t, room, index});
    }

    void ForgetTail(uint8_t* t);
    void ForgetCopy(uint32_t thread)
    {
        auto t = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(thread));
        if (t == nullptr)
            return;
        std::erase_if(s_replayThreads, [t](const ReplayThread& r) { return r.thread == t; });
        ForgetTail(t);
    }

    bool IsReplayThread(uint8_t* t)
    {
        for (size_t i = 0; i < s_replayThreads.size(); i++)
        {
            ReplayThread& r = s_replayThreads[i];
            if (r.thread != t)
                continue;
            uint16_t room;
            uint8_t index;
            // The slot was reused by another trigger (or freed): no longer our replay.
            if (t[0] == 0 || !ThreadTrigger(t, room, index) || room != r.room || index != r.index)
            {
                s_replayThreads.erase(s_replayThreads.begin() + i);
                return false;
            }
            return true;
        }
        return false;
    }

    struct ItemOpDef
    {
        int opcode;
        const char* name;
    };
    constexpr ItemOpDef kItemOps[] = {{0x3C, "item_get"}, {0x3F, "item_sub"}, {0x79, "Sub_GetItem"}, {0xBF, "ItemPut"}};
    constexpr size_t kItemOpCount = sizeof(kItemOps) / sizeof(kItemOps[0]);
    OpFn s_origItem[kItemOpCount];

    int ItemOp(size_t i, uint8_t* t)
    {
        if (t != nullptr && IsReplayThread(t))
        {
            uint16_t room;
            uint8_t index;
            ThreadTrigger(t, room, index);
            char code[16];
            RoomCode(room, code);
            uint32_t a = 0, b = 0;
            ::game::script::cEventCmd::argLoad(ThreadAt(t), &a, &b);
            Log("coop: story: %s %u, %d in the replay of %s T%d skipped here (the other player's run gives it)", kItemOps[i].name, a & 0xFFFF,
                static_cast<int16_t>(b & 0xFFFF), code, index);
            AdvanceOp(t);
            return 1;
        }
        return s_origItem[i](t);
    }

    // ParamFlagMB in a tail whose FlagParamMB of that slot was skipped (SkippedParamSlots).
    struct TailParamSlots
    {
        uint8_t* thread;
        uint16_t room;
        uint8_t index;
        uint32_t slots;
    };
    std::vector<TailParamSlots> s_tailParamSlots;
    OpFn s_origParamFlagMB;

    bool LiveThreadMark(uint8_t* t, uint16_t room, uint8_t index);

    void NoteTailParamSlots(uint8_t* t, uint16_t room, uint8_t index, uint32_t slots)
    {
        std::erase_if(s_tailParamSlots, [t](const TailParamSlots& s) { return s.thread == t || !LiveThreadMark(s.thread, s.room, s.index); });
        s_tailParamSlots.push_back({t, room, index, slots});
    }

    int __cdecl Hook_ParamFlagMB(uint8_t* t)
    {
        if (t != nullptr && !s_tailParamSlots.empty())
        {
            auto script = ThreadAt(t)->mpScript;
            int32_t pc = ThreadAt(t)->mPc;
            unsigned slot = script != nullptr ? (static_cast<unsigned>(script[pc + 2]) << 8) | script[pc + 3] : 32;
            for (size_t i = 0; i < s_tailParamSlots.size(); i++)
            {
                TailParamSlots& m = s_tailParamSlots[i];
                if (m.thread != t)
                    continue;
                if (!LiveThreadMark(t, m.room, m.index))
                {
                    s_tailParamSlots.erase(s_tailParamSlots.begin() + static_cast<std::ptrdiff_t>(i));
                    break;
                }
                if (slot < 32 && (m.slots & (1u << slot)) != 0)
                {
                    unsigned flag = (static_cast<unsigned>(script[pc + 4]) << 8) | script[pc + 5];
                    char code[16];
                    RoomCode(m.room, code);
                    Log("coop: story: ParamFlagMB %u, %u in the rest of %s T%d skipped here: its FlagParamMB ran on the other PC only "
                        "(the flags come by sync)",
                        slot, flag, code, m.index);
                    AdvanceOp(t);
                    return 1;
                }
                break;
            }
        }
        return s_origParamFlagMB(t);
    }

    template <size_t I>
    int __cdecl Hook_ItemOp(uint8_t* t)
    {
        return ItemOp(I, t);
    }
    template <size_t... I>
    OpFn MakeItemHook(size_t i, std::index_sequence<I...>)
    {
        OpFn fns[] = {&Hook_ItemOp<I>...};
        return fns[i];
    }

    // --- PlayerCheck after a skipped character change ---------------------------------------------------
    // In single-player CharChange2 hands control to the other character, and the script's next
    // PlayerCheck (op 0x81, 0x569C30: thread +0x30 = 0 Rebecca / 1.0 Billy, the controlled unit)
    // picks the branch for that character. When the op is skipped here (KeepOwn: each player keeps
    // their own), PlayerCheck would still see this PC's character, and the two PCs take different
    // branches (tr00 T3: the Rebecca PC played Demo 14 "Rebecca runs" while the Billy PC played
    // Demo 13 "Billy runs", Flag 109 = 1). A thread whose character change was skipped gets the
    // other character from PlayerCheck until it ends.
    struct SwappedThread
    {
        uint8_t* thread;
        uint16_t room;
        uint8_t index;
    };
    std::vector<SwappedThread> s_swappedThreads;
    OpFn s_origPlayerCheck;

    bool LiveThreadMark(uint8_t* t, uint16_t room, uint8_t index)
    {
        uint16_t r;
        uint8_t i;
        return t[0] != 0 && ThreadTrigger(t, r, i) && r == room && i == index;
    }

    void ToggleSwapped(uint8_t* t)
    {
        uint16_t room;
        uint8_t index;
        if (!ThreadTrigger(t, room, index))
            return;
        std::erase_if(s_swappedThreads, [](const SwappedThread& s) { return !LiveThreadMark(s.thread, s.room, s.index); });
        for (size_t i = 0; i < s_swappedThreads.size(); i++)
            if (s_swappedThreads[i].thread == t)
            {
                s_swappedThreads.erase(s_swappedThreads.begin() + i); // changed back
                return;
            }
        s_swappedThreads.push_back({t, room, index});
    }

    void ForgetSwapped(uint8_t* t)
    {
        if (t != nullptr)
            std::erase_if(s_swappedThreads, [t](const SwappedThread& s) { return s.thread == t; });
    }

    bool IsSwapped(uint8_t* t)
    {
        for (size_t i = 0; i < s_swappedThreads.size(); i++)
            if (s_swappedThreads[i].thread == t)
            {
                if (LiveThreadMark(t, s_swappedThreads[i].room, s_swappedThreads[i].index))
                    return true;
                s_swappedThreads.erase(s_swappedThreads.begin() + i);
                return false;
            }
        return false;
    }

    int __cdecl Hook_PlayerCheck(uint8_t* t)
    {
        int r = s_origPlayerCheck(t);
        if (t != nullptr && Active() && IsSwapped(t))
        {
            float v = ThreadAt(t)->mResult;
            ThreadAt(t)->mResult = v != 0.0f ? 0.0f : 1.0f;
            uint16_t room;
            uint8_t index;
            ThreadTrigger(t, room, index);
            char code[16];
            RoomCode(room, code);
            Log("coop: story: PlayerCheck in %s T%d: %s (the character change was skipped here)", code, index, v != 0.0f ? "Rebecca" : "Billy");
        }
        return r;
    }

    // --- Rebecca's fall into dm05 (split 7 -> 8, M9) ----------------------------------------------------------
    // dm02 T5 ends with CharChange2 (to Billy) and EventProc 44 (0x57FE40): it moves Rebecca's unit into
    // dm05 (scene 0x5B), unloads dm02 (0x61DEE0(0x58)) and makes Billy's scene the current one. In
    // single-player Billy is still in the room he was left in. On the Billy PC the script goes on after
    // the skipped CharChange2 (KeepOwn), Rebecca is the spectator's parked puppet, and Billy can be in
    // dm02 himself (pulled in for Movie 17): his scene was the one unloaded and 0x61ECD0 read through a
    // null scene (crash at 0x61ECDC). There the op is skipped: Billy stays where he is, and Rebecca's
    // player follows him as a spectator until dm05 T5.
    //
    // T1 after the fall (story::WaitsForRebeccaOut) shows Billy's map with EventProcWait 31 (0x57D780:
    // pushPhase 11), then turns the screen back on (scene_disp_on, cineout2). The spectating Rebecca
    // PC replays it for those, without the map: a spectator's Esc is ignored, so the map stayed open.
    constexpr uint16_t kEventProcFall = 44, kEventProcMap = 31;
    OpFn s_origEventProc, s_origEventProcWait;

    bool IsReplayThread(uint8_t* t);
    int EventProcOp(uint8_t* t, OpFn orig, const char* name)
    {
        // M15: the map (EventProcWait 31) in a spectator's copy of the other player's run: not opened
        // (a spectator's Esc is held back, so it couldn't close it).
        if (t != nullptr && Active() && s_story->Splits().LocalSpectating() && ThreadAt(t)->mStep == 0 && IsReplayThread(t))
        {
            uint32_t a = 0, b = 0;
            ::game::script::cEventCmd::argLoad(ThreadAt(t), &a, &b);
            if ((a & 0xFFFF) == kEventProcMap)
            {
                uint16_t room;
                uint8_t index;
                ThreadTrigger(t, room, index);
                char code[16];
                RoomCode(room, code);
                Log("coop: story: %s %u in the copy of %s T%d skipped here: the map is the other player's; this player spectates", name, kEventProcMap, code, index);
                AdvanceOp(t);
                return 1;
            }
        }
        if (t != nullptr && Active() && s_story->Splits().RoleOf(story::kRebecca) == story::Role::Spectate)
        {
            uint32_t a = 0, b = 0;
            ::game::script::cEventCmd::argLoad(ThreadAt(t), &a, &b);
            uint16_t n = static_cast<uint16_t>(a & 0xFFFF);
            bool skip = (n == kEventProcFall && LocalChar() == story::kBilly) || (n == kEventProcMap && LocalChar() == story::kRebecca);
            if (skip)
            {
                uint16_t room;
                uint8_t index;
                ThreadTrigger(t, room, index);
                char code[16];
                RoomCode(room, code);
                Log("coop: story: %s %u in %s T%d skipped here: %s", name, n, code, index,
                    n == kEventProcFall ? "Rebecca (the other player) spectates, Billy stays in his room" : "the map is Billy's; this player spectates");
                AdvanceOp(t);
                return 1;
            }
        }
        return orig(t);
    }

    // --- sh1d's winch: EventProc 10 and the other player's pending pose (16 Dec 2026 session, item 16) -----------------
    // EventProc 10 (sEventScript::pool, 0x5831C0) answers r0 = 0 when the main or the sub unit plays motion 0x73
    // (getPlayerAnimNo2: Billy holding the winch), else 1. sh1d T17 (RoomAuto, started by flag 185) lowers the cage on
    // 1, and sh1d T15 (Rebecca takes the Facility Key) only goes on with 0. Here the sub unit is the other player's
    // puppet, whose motion lags that player's by the network, and right after the winch (the rest of T8 skipped the
    // pose on this PC: s_pendingPose) it still played Billy's motion from before it: the host's T17 dropped the cage
    // there 0.6 s before the pose arrived (pose_pending.h). So the other player's character also counts while its
    // latest state plays 0x73 or its pose is pending; this PC's own unit and the puppet are what the game reads.
    constexpr uint16_t kEventProcPool = 10;
    constexpr uint16_t kMotionWinch = 0x73;
    story::PendingPose s_pendingPose;
    bool s_poolHeldByOther = false; // the last EventProc 10 answered "held" only because of the other player (logged on change)
    bool PeerSpectating();

    int PoolOp(uint8_t* t)
    {
        int r = EventProcOp(t, s_origEventProc, "EventProc");
        uint16_t remote = 0xFFFF;
        enhanced::coop::RemotePlayerMotion(remote);
        bool here = s_localRoom != sync::kNoRoom && s_peerRoom == s_localRoom && !PeerSpectating();
        uint32_t since = NowMs() - s_pendingPose.SinceMs();
        bool other = s_pendingPose.Plays(kMotionWinch, here, s_localRoom, remote, NowMs());
        bool overridden = other && ThreadAt(t)->mResult != 0.0f;
        uint16_t room;
        uint8_t index;
        ThreadTrigger(t, room, index);
        char code[16];
        RoomCode(room, code);
        if (overridden)
        {
            ThreadAt(t)->mResult = 0.0f;
            if (!s_poolHeldByOther)
            {
                char why[96];
                if ((remote & 0xFF) == kMotionWinch)
                    std::snprintf(why, sizeof why, "its latest state plays 0x%04X", remote);
                else
                    std::snprintf(why, sizeof why, "its pose (the skipped PlayerEventStart, %u ms ago) hasn't arrived yet", since);
                Log("coop: story: EventProc 10 in %s T%d: %s holds the winch on the other PC (%s; the puppet here plays 0x%04X): held", code,
                    index == story::kNoTrigger ? -1 : index, CharName(LocalChar() == story::kBilly ? story::kRebecca : story::kBilly), why,
                    PartnerUnit() != nullptr ? PartnerUnit()->mMotion0 : 0xFFFF);
            }
        }
        else if (s_poolHeldByOther)
            Log("coop: story: EventProc 10 in %s T%d: %s (the other player's latest motion 0x%04X)", code, index == story::kNoTrigger ? -1 : index,
                ThreadAt(t)->mResult != 0.0f ? "nobody holds the winch now" : "held here", remote);
        s_poolHeldByOther = overridden;
        return r;
    }

    int __cdecl Hook_EventProc(uint8_t* t)
    {
        if (t != nullptr && Active())
        {
            uint32_t a = 0, b = 0;
            ::game::script::cEventCmd::argLoad(ThreadAt(t), &a, &b);
            if ((a & 0xFFFF) == kEventProcPool)
                return PoolOp(t);
        }
        return EventProcOp(t, s_origEventProc, "EventProc");
    }

    // pl18 T2's EventProcWait 24 (one per valve, see below) passes only while Rebecca's unit plays the turn
    // live. A PC that reaches the wait for valve n after she has finished it (its shutter movie for the
    // previous valve ended later, or it was in a menu) would wait forever: a wait whose valve flag is
    // already set passes at once. s_valveWaitsPassed counts this run's passed waits (= the valve it waits for).
    constexpr uint16_t kEventProcValve = 24;
    int s_valveWaitsPassed;
    int ValveFlagsSet();

    // EventProcWait 30 (0x585820): waits until the first three arranged enemies of the thread's room
    // are no longer alive (0x521A00: the motion's end bit +0x4A6 & 4 clear and +0x1004 > 0). tr06 T9/T10
    // wait so after the train's first zombies. On the PC whose enemies are puppets the owner decides
    // (M14, bug 2): a puppet's death plays out by its own routines and can end in another motion (a type
    // 0x51 corpse looped motion 0x0C there, the owner's lay still in 0x16), so the wait held 13 s past
    // the owner's and Movie 8 started without this PC. EnemyEventProcDead reads the owner's states.
    constexpr uint16_t kEventProcEnemiesDead = 30;
    constexpr uint16_t kEventProcLeechLow = 23; // pl18 T2: the Queen Leech below 2 HP (0x583ED0)

    bool IsPuzzleProc(uint8_t* t, uint16_t proc);
    void SendPuzzleObjects(uint8_t* t, uint16_t proc);

    int __cdecl Hook_EventProcWait(uint8_t* t)
    {
        if (t == nullptr)
            return EventProcOp(t, s_origEventProcWait, "EventProcWait");
        uint32_t a = 0, b = 0;
        ::game::script::cEventCmd::argLoad(ThreadAt(t), &a, &b);
        if (Active() && IsPuzzleProc(t, static_cast<uint16_t>(a & 0xFFFF)))
        {
            int r = EventProcOp(t, s_origEventProcWait, "EventProcWait");
            SendPuzzleObjects(t, static_cast<uint16_t>(a & 0xFFFF));
            return r;
        }
        if ((a & 0xFFFF) == kEventProcEnemiesDead)
        {
            int dead = enhanced::coop::EnemyEventProcDead(static_cast<uint16_t>(ThreadAt(t)->mRoom));
            if (dead == 1)
            {
                uint16_t room;
                uint8_t index;
                ThreadTrigger(t, room, index);
                char code[16];
                RoomCode(room, code);
                Log("coop: story: EventProcWait 30 in %s T%d passes: the enemies' owner has them dead", code, index);
                AdvanceOp(t);
                return 1;
            }
            if (dead == 0)
            {
                ThreadAt(t)->mStep = 1; // what the op does while it waits (0x56AD80)
                return 0;
            }
        }
        // The Queen Leech's HP on its puppet is the owner's only once an owner state came (enemy_glue).
        if ((a & 0xFFFF) == kEventProcLeechLow && enhanced::coop::EnemyEventProcLeechLow(static_cast<uint16_t>(ThreadAt(t)->mRoom)) == 0)
        {
            ThreadAt(t)->mStep = 1; // what the op does while it waits (0x56AD80)
            return 0;
        }
        if (!Active())
            return EventProcOp(t, s_origEventProcWait, "EventProcWait");
        if ((a & 0xFFFF) != kEventProcValve)
            return EventProcOp(t, s_origEventProcWait, "EventProcWait");
        int set = ValveFlagsSet();
        if (set < 0)
        {
            s_valveWaitsPassed = 0; // the valve phase isn't on: a new run starts from the first valve
            return EventProcOp(t, s_origEventProcWait, "EventProcWait");
        }
        if (set > s_valveWaitsPassed)
        {
            Log("coop: story: EventProcWait 24 for valve %d passes: Rebecca already turned it", s_valveWaitsPassed + 1);
            s_valveWaitsPassed++;
            AdvanceOp(t);
            return 1;
        }
        int32_t pc = ThreadAt(t)->mPc;
        int r = EventProcOp(t, s_origEventProcWait, "EventProcWait");
        if (ThreadAt(t)->mPc != pc)
            s_valveWaitsPassed++;
        return r;
    }

    // --- The pl18 valves (split 11, M10) --------------------------------------------------------------------
    // After the Queen Leech drops below 2 HP, pl18 T2 (Local, runs on both PCs) plays Demo 124, shows the
    // Gate Operation Manual, sets flag 377 and starts the partner AI's valve job (PlayerEventStart 6:
    // cPlayerSubThink +0xD0 = 0x12, 0x4F1520). In single-player AI Rebecca walks to the four roof shutter
    // valves in turn (stand points below, + the scene's offset), turns each one four times (motion 0x75:
    // frames 0..280, then 100..280 three more times; SE 0xF524 at frame 40; the wheel object (0x70, id 0x5D)
    // plays its motion 1) and sets flag 378 + n. For each valve T2 waits in EventProcWait 24 (0x583990)
    // until the partner plays motion 0x75 (and cuts the camera to her), then for the flag, then plays the
    // shutter's movie (40, 41, 42, 43); after the fourth valve TimeAttackEnd and the ending.
    //
    // In co-op both characters are players (CharChange2 KeepOwn): Billy's player fights the Queen Leech and
    // Rebecca's player turns the valves. On the Rebecca PC, Action within kValveReach of the next valve's
    // stand point turns it: the player is put in the think state (0, 0xE) (no handlers: the AI's own turning
    // state), stood at the valve, and the motion is played the AI's way; the flag reaches the Billy PC by the
    // flag sync. A hit (the think leaves (0, 0xE)) or a room change ends the turn without the flag; Action
    // starts it again. EventProcWait 24 looks at Rebecca's unit on either PC (the call of 0x96CD30 at
    // 0x5839D5 is patched): the controlled one on the Rebecca PC, the partner (her puppet) on the Billy PC.
    // The wheel and its sound play on both PCs while Rebecca's unit plays 0x75 at a valve.
    constexpr uint16_t kRoomPl18 = 165;
    constexpr uint16_t kFlagValvePhase = 377, kFlagValve0 = 378;
    constexpr uint16_t kValveMotion = 0x75;
    constexpr int kValveTurns = 4;
    constexpr float kValveFirstEnd = 280.0f, kValveRepeatStart = 100.0f, kValveSeFrame = 40.0f;
    constexpr float kValveWheelLo = 35.0f, kValveWheelHi = 90.0f, kValveWheelLate = 215.0f;
    constexpr float kValveReach = 110.0f;         // Action this close to the stand point (xz)
    // Open items day (16 Dec 2026): and facing the valve, within this of the stand's facing (M10 had no facing check:
    // an Action with her back to the wheel turned it). 80 degrees: the stand's facing is the wheel's normal, and a
    // player beside the wheel looks at it from up to ~60 degrees off it.
    constexpr float kValveFacing = 1.40f;
    constexpr uint16_t kValveSe = 0xF524;
    struct ValveStand
    {
        float x, z, angle;                        // room coordinates; facing (cos a, 0, -sin a)
        int objectIndex;                          // nth (0x70, 0x5D) object of pl18
    };
    // From 0x4F1520 state 1 (its stack table) and state 6 (indexes 0, 3, 1, 2).
    constexpr ValveStand kValveStands[4] = {
        {421.615f, 1956.454f, 3.141593f, 0}, {217.712f, 571.806f, -1.570796f, 3}, {2279.074f, 1946.187f, 1.570796f, 1}, {123.692f, 1323.769f, -1.570796f, 2}};
    constexpr uintptr_t kValveGetSubCall = 0x5839D5; // call 0x96CD30 (sPlayer partner getter) in EventProc 24
    constexpr uintptr_t kGetSub = 0x96CD30;    // sPlayer::getSub: the call's target, checked before the patch


    constexpr uint32_t kSolidValve = 0x200;



    enum class ValveStage : uint8_t { Idle, Turning, Releasing };
    struct ValveDriver
    {
        ValveStage stage = ValveStage::Idle;
        int valve = -1;
        int turnsLeft = 0;
        ::game::chara::uCharaBase* obj = nullptr;
        float from[3] = {}, to[3] = {};
        uint32_t sinceMs = 0;
        bool actionWas = false;
    };
    ValveDriver s_valve;
    // Wheel and sound, on both PCs: Rebecca's unit's last frame of 0x75 and its valve.
    float s_valveLastFrame = -1.0f;
    int s_valveObserved = -1;

    // A player's motion id without its bank (0x50E0A0: +0x4A4 & 0xFF), as EventProc 24 compares it.
    uint16_t PlayerMotionId(const ::game::chara::uPlayerBase* unit) { return static_cast<uint16_t>(unit->mMotion0 & 0xFF); }

    ::game::chara::uPlayerBase* RebeccaUnit() { return LocalChar() == story::kRebecca ? LocalUnit() : PartnerUnit(); }

    // Alone in a co-op session (the other player dropped out or quit): the Rebecca PC still turns the valves itself.
    // The game's turner is the AI partner's job (PlayerEventStart 6), and here Rebecca is the player and Billy the AI:
    // the host left alone in pl18 during the valve phase had no way to turn a valve until the guest came back. The
    // story sync is gone then (DropStory), so the driver runs without it: no barrier, no split roles.
    bool ValveAlone()
    {
        return s_story == nullptr && Opt().story && enhanced::coop::GetConfig().session && LocalChar() == story::kRebecca &&
               enhanced::coop::StorySoloCharacter() == 1;
    }

    bool LocalSpectatingNow() { return s_story != nullptr && s_story->Splits().LocalSpectating(); }

    // EventProc 24's partner (the valve turner): Rebecca's unit on this PC during a co-op story, and alone.
    ::game::chara::uPlayerBase* __fastcall Hook_ValvePartner(::game::chara::sPlayer* players)
    {
        if ((Active() || ValveAlone()) && players != nullptr && LocalChar() == story::kRebecca)
            return players->mpControlled;
        return players->getSub();
    }

    // How many valves are turned (they go in order), or -1 when the valve phase isn't on.
    int ValveFlagsSet()
    {
        if (!GetFlag(kFlagValvePhase))
            return -1;
        int n = 0;
        while (n < 4 && GetFlag(static_cast<uint16_t>(kFlagValve0 + n)))
            n++;
        return n;
    }

    // The next valve to turn (0..3), or -1 when the valve phase isn't on or all four are done.
    int NextValve()
    {
        if (!GetFlag(kFlagValvePhase))
            return -1;
        for (int n = 0; n < 4; n++)
            if (!GetFlag(static_cast<uint16_t>(kFlagValve0 + n)))
                return n;
        return -1;
    }

    bool ValveStandWorld(const ::game::chara::uPlayerBase* unit, int n, float (&out)[3])
    {
        auto scene = unit != nullptr ? unit->mpScene : nullptr;
        if (scene == nullptr || n < 0 || n > 3)
            return false;
        out[0] = kValveStands[n].x + scene->mOrigin[0];
        out[1] = scene->mOrigin[1];
        out[2] = kValveStands[n].z + scene->mOrigin[2];
        return true;
    }

    float DistXZ(const ::game::chara::uPlayerBase* unit, const float (&p)[3])
    {
        float dx = unit->mPos[0] - p[0], dz = unit->mPos[2] - p[2];
        return std::sqrt(dx * dx + dz * dz);
    }

    ::game::chara::uCharaBase* ValveObject(int n)
    {
        auto arrange = ::game::arrange::sArrange::m_instance;
        auto gc = ::game::chara::sGameChara::m_instance;
        if (arrange == nullptr || gc == nullptr || n < 0 || n > 3)
            return nullptr;
        int slot = arrange->getUID_AreaTypeOffset(kRoomPl18, 0x70, 0x5D, kValveStands[n].objectIndex);
        return slot >= 0 ? gc->getInfoUID(slot) : nullptr;
    }

    // The yaw (setYaw, forward (sin y, 0, cos y)) that faces the AI's direction (cos a, 0, -sin a).
    float ValveYaw(int n) { return std::atan2(std::cos(kValveStands[n].angle), -std::sin(kValveStands[n].angle)); }

    bool ActionPressed()
    {
        auto pad = ::game::pad::sGamePad::mpInstance;
        if (pad == nullptr || enhanced::coop::MenuPadBlocked())
            return false;
        auto in = pad->getPlayerPad(0);
        if (in == nullptr)
            return false;
        return in->actionPressed();
    }

    void ThinkState(const ::game::chara::uPlayerBase* unit, int& state, int& sub)
    {
        auto think = unit->mpThink;
        state = think != nullptr ? think->mState : -1;
        sub = think != nullptr ? think->mSub : -1;
    }

    // The wheel's motion and the turn's sound for Rebecca's unit at valve n (the AI's state 8 rules).
    void AnimateValve(::game::chara::uPlayerBase* rebecca, ::game::chara::uCharaBase* obj, float last, float frame)
    {
        auto sound = ::game::sound::sBH0Sound::mpInstance;
        bool looped = frame < last;
        if (sound != nullptr && frame >= kValveSeFrame && (last < kValveSeFrame || looped))
            sound->FXReq3D(rebecca->mPos, kValveSe, 0xFF, 0x40);
        if (obj == nullptr)
            return;
        bool idle = obj->motionEnded(0) || (obj->mMotionState0 & 0x10) != 0;
        bool window = frame < kValveWheelHi ? frame >= kValveWheelLo : frame >= kValveWheelLate;
        if (idle && window)
            obj->animSet(1, ::game::chara::uCharaBase::sMotionFlags, 0.0f, 0.0f);
    }

    void ValveRelease(::game::chara::uPlayerBase* local, bool done)
    {
        if (local != nullptr)
        {
            local->mpHeld = nullptr;
            local->offCommonFlag(kSolidValve);
            int state = 0, sub = 0;
            ThinkState(local, state, sub);
            if (state == 0 && sub == 0xE)
                local->mpThink->setRoutine(0, 0, 0);
        }
        // Looked up again: the release can come after a movie, a game over or a reload into pl18, and
        // the wheel object of the turn's start may be gone by then.
        if (done && local != nullptr && BaseRoomOfUnit(local) == kRoomPl18)
        {
            if (auto obj = ValveObject(s_valve.valve))
                obj->animSet(0, ::game::chara::uCharaBase::sMotionFlags, 0.0f, 0.0f);
        }
        s_valve.stage = ValveStage::Idle;
        s_valve.obj = nullptr;
    }

    // Rebecca's PC: Action at the next valve turns it.
    void UpdateValveDriver(::game::chara::uPlayerBase* local, uint32_t now)
    {
        bool action = ActionPressed();
        bool pressed = action && !s_valve.actionWas;
        s_valve.actionWas = action;
        int next = NextValve();
        switch (s_valve.stage)
        {
        case ValveStage::Idle:
        {
            if (next < 0 || !pressed || local->mLife <= 0 || (s_story != nullptr && s_story->Barrier().ShouldHold()))
                return;
            float stand[3];
            if (!ValveStandWorld(local, next, stand) || DistXZ(local, stand) > kValveReach)
                return;
            float yaw = 2.0f * std::atan2(local->mQuat[1], local->mQuat[3]);
            float off = std::remainder(yaw - ValveYaw(next), 6.2831853f);
            if (std::fabs(off) > kValveFacing)
            {
                Log("coop: story: valve %d: Action %.0f units from it, but facing %.0f degrees away: not turned", next + 1, DistXZ(local, stand),
                    std::fabs(off) * 57.29578f);
                return;
            }
            int state = 0, sub = 0;
            ThinkState(local, state, sub);
            if (state != 0 || local->mpThink == nullptr)
                return; // aiming, hit or in an event: not now
            s_valve.valve = next;
            s_valve.obj = ValveObject(next);
            s_valve.turnsLeft = kValveTurns;
            s_valve.sinceMs = now;
            for (int i = 0; i < 3; i++)
            {
                s_valve.from[i] = local->mPos[i];
                s_valve.to[i] = stand[i];
            }
            s_valve.to[1] = s_valve.from[1];
            local->mpThink->setRoutine(0, 0xE, 0);
            local->mpHeld = s_valve.obj;
            local->onCommonFlag(kSolidValve);
            local->setAngle(ValveYaw(next));
            local->animSet(kValveMotion, ::game::chara::uCharaBase::sMotionFlags, 10.0f, 0.0f);
            s_valve.stage = ValveStage::Turning;
            Log("coop: story: valve %d (flag %u): Rebecca turns it here (from %.0f units; wheel object %s)", next + 1, kFlagValve0 + next,
                DistXZ(local, stand), s_valve.obj != nullptr ? "found" : "not found");
            return;
        }
        case ValveStage::Turning:
        {
            int state = 0, sub = 0;
            ThinkState(local, state, sub);
            if (state != 0 || sub != 0xE || PlayerMotionId(local) != kValveMotion)
            {
                Log("coop: story: valve %d: the turn was interrupted (think %d/%d, motion 0x%X); Action at the valve again", s_valve.valve + 1, state, sub,
                    local->mMotion0);
                ValveRelease(local, false);
                return;
            }
            // Into place over 0.3 s, as the AI's state 7 does.
            float t = std::min(1.0f, static_cast<float>(now - s_valve.sinceMs) / 300.0f);
            for (int i = 0; i < 3; i += 2)
                local->mPos[i] = s_valve.from[i] + (s_valve.to[i] - s_valve.from[i]) * t;
            if (local->mFrame0 < kValveFirstEnd)
                return;
            if (--s_valve.turnsLeft > 0)
            {
                local->animSet(kValveMotion, ::game::chara::uCharaBase::sMotionFlags, 0.0f, kValveRepeatStart);
                return;
            }
            if (auto flags = ::game::flag::sFlagManager::m_instance)
                flags->set(kFlagValve0 + s_valve.valve, 1);
            Log("coop: story: valve %d turned: flag %u set", s_valve.valve + 1, kFlagValve0 + s_valve.valve);
            s_valve.stage = ValveStage::Releasing;
            s_valve.sinceMs = now;
            return;
        }
        case ValveStage::Releasing:
            if (now - s_valve.sinceMs >= 300)
                ValveRelease(local, true);
            return;
        }
    }

    void ValveOnPlayable(uint32_t now)
    {
        auto local = LocalUnit();
        bool here = local != nullptr && BaseRoomOfUnit(local) == kRoomPl18;
        if (s_valve.stage != ValveStage::Idle && (!here || LocalSpectatingNow()))
            ValveRelease(local, false);
        if (!here)
        {
            s_valveLastFrame = -1.0f;
            return;
        }
        if (LocalChar() == story::kRebecca && !LocalSpectatingNow())
            UpdateValveDriver(local, now);
        // The wheel and the sound, for Rebecca's unit on either PC.
        auto rebecca = RebeccaUnit();
        if (rebecca == nullptr || BaseRoomOfUnit(rebecca) != kRoomPl18 || PlayerMotionId(rebecca) != kValveMotion)
        {
            s_valveLastFrame = -1.0f;
            s_valveObserved = -1;
            return;
        }
        if (s_valveObserved < 0)
        {
            for (int n = 0; n < 4; n++)
            {
                float stand[3];
                if (ValveStandWorld(rebecca, n, stand) && DistXZ(rebecca, stand) <= kValveReach)
                    s_valveObserved = n;
            }
        }
        float frame = rebecca->mFrame0;
        if (s_valveObserved >= 0 && s_valveLastFrame >= 0.0f)
            AnimateValve(rebecca, ValveObject(s_valveObserved), s_valveLastFrame, frame);
        s_valveLastFrame = frame;
    }

    // The status line on the Rebecca PC while a valve waits for her.
    bool ValveHint(char* out, size_t size)
    {
        if (LocalChar() != story::kRebecca || s_valve.stage != ValveStage::Idle)
            return false;
        auto local = LocalUnit();
        if (local == nullptr || BaseRoomOfUnit(local) != kRoomPl18)
            return false;
        int next = NextValve();
        if (next < 0)
            return false;
        std::snprintf(out, size, "valve %d/4: Action at it", next + 1);
        return true;
    }

    // --- Saving (M9) -------------------------------------------------------------------------------------
    // A typewriter's script runs `save_point` (op 0x51, 0x57A9D0): its message ("Will you save?"; the ink
    // ribbon check), then the save screen (phase 6). cSaveManager_opSave (0x613080) fills the slot from
    // this PC's own state (0x6136D0: game state, flags, sArrange, items, the player and partner units)
    // and writes the whole save file (0x8B3280). On the guest that state is the host's world as this PC
    // mirrors it, with the other player's character as a puppet partner, and a co-op session starts from
    // the host's save anyway (the guest's world is the host's when it joins). So only the host saves:
    // the guest's typewriter does nothing (no ink ribbon used) and the status line says so for 5 s.
    // `save_point id | 0x80` (the item box of the Box mode, see Item-Box-Model) is left alone.
    constexpr unsigned kOpSavePoint = 0x51;
    constexpr uint8_t kSavePointItemBox = 0x80;
    constexpr uint32_t kSaveNoteMs = 5000;
    OpFn s_origSavePoint;
    uint32_t s_saveNoteUntil;
    const uint8_t* s_typewriterLogged; // the save point (its thread) whose typewriter was logged
    const char* s_saveNote = "only the host saves";
    const uint8_t* s_boxGateThread; // the save point that asked for the item box (one ask per run)
    int s_boxGateResult;
    uint32_t s_boxGateLastMs; // its last call (a thread reused by a later save point asks again)

    int __cdecl Hook_SavePoint(uint8_t* t)
    {
        // M15: the other player's typewriter or item box (in a copy of its run) isn't opened here.
        if (t != nullptr && Active() && ThreadAt(t)->mStep == 0 && IsReplayThread(t))
        {
            uint16_t room;
            uint8_t index;
            ThreadTrigger(t, room, index);
            char code[16];
            RoomCode(room, code);
            Log("coop: story: save_point in the copy of %s T%d not opened here: the other player's", code, index);
            AdvanceOp(t);
            return 1;
        }
        // Test session fixes (16 Dec 2026): both players save at a typewriter, each to its own save file, as in
        // single player (the ink ribbon from the bag of the character this player controls: the save point checks
        // the controlled unit's bag, 0x57AD03). The file is read first (SyncTypewriterRead): on the guest the save
        // screen writes the whole file from a mirror that was never read, or is older than the host's last save.
        bool typewriter = false;
        // Follow-ups (16 Dec 2026): the item box is one player's at a time (box_sync.h BoxLock). A save point that can
        // open it (a box's with item_box=box, a typewriter's with item_box=typewriter) asks for it before it starts;
        // the guest waits for the host's answer here. A box's save point the other player has does nothing (a note
        // says so); a typewriter's goes on, and its "Use" is refused at the choice.
        int boxMode = enhanced::ItemBoxMode();
        if (t != nullptr && Active() && boxMode != 0)
        {
            if (ThreadAt(t)->mStep == 0 && (s_boxGateThread != t || NowMs() - s_boxGateLastMs > 1000))
            {
                uint32_t a = 0, b = 0;
                ::game::script::cEventCmd::argLoad(ThreadAt(t), &a, &b);
                bool boxPoint = (a & kSavePointItemBox) != 0;
                if (boxPoint == (boxMode == 2))
                {
                    int lock = enhanced::coop::SyncBoxLockTry(boxPoint);
                    if (lock == 0)
                        return 0; // the host's answer: this op again next frame
                    s_boxGateThread = t;
                    s_boxGateResult = lock;
                    if (lock < 0 && boxPoint)
                    {
                        s_boxGateThread = nullptr;
                        AdvanceOp(t);
                        return 1;
                    }
                }
            }
            if (s_boxGateThread == t)
            {
                s_boxGateLastMs = NowMs();
                enhanced::coop::SyncBoxLockHeartbeat();
            }
        }
        if (t != nullptr && Active() && ThreadAt(t)->mStep == 0)
        {
            uint32_t a = 0, b = 0;
            ::game::script::cEventCmd::argLoad(ThreadAt(t), &a, &b);
            if ((a & kSavePointItemBox) == 0)
            {
                typewriter = true;
                int read = enhanced::coop::SyncTypewriterRead(t);
                if (read == 0)
                    return 0; // the read runs: this op again next frame
                if (read < 0)
                {
                    s_saveNote = "no save: the save file couldn't be read";
                    uint32_t now = NowMs();
                    s_saveNoteUntil = (now + kSaveNoteMs) == 0 ? 1 : now + kSaveNoteMs;
                    enhanced::coop::SyncTypewriterEnd();
                    AdvanceOp(t);
                    return 1;
                }
                if (s_typewriterLogged != t)
                {
                    uint16_t room;
                    uint8_t index;
                    ThreadTrigger(t, room, index);
                    char code[16];
                    RoomCode(room, code);
                    Log("coop: story: typewriter in %s T%d: %s saves here (its own save file, its own character's ink ribbon)", code, index,
                        IsHost() ? "the host" : "the guest");
                    s_typewriterLogged = t;
                }
            }
        }
        int r = s_origSavePoint(t);
        if (r != 0 && (typewriter || (t != nullptr && t == s_typewriterLogged)))
        {
            enhanced::coop::SyncTypewriterEnd();
            s_typewriterLogged = nullptr;
        }
        if (r != 0 && t != nullptr && t == s_boxGateThread)
        {
            s_boxGateThread = nullptr;
            if (s_boxGateResult > 0)
                enhanced::coop::SyncBoxLockDone("the save point ended");
        }
        return r;
    }

    // --- Character ops in the rest of the other player's run (M9) ---------------------------------------
    // A character op's U4 subject is 0x20000 (the controlled character: in single-player the one whose
    // player ran the trigger) or 0x30000 (the partner). The rest of a trigger the other PC ran (the tail
    // after a direct playback) runs here with this PC's own character as 0x20000, which is the wrong
    // one: sh1d T8 (Billy at the winch, split 5) has PlayerEventStart 4, HideWeapon / MemoryWeapon
    // 0x20000 and ChPosSet 0x20000 after Demo 38, and the Rebecca PC's tail posed Rebecca at the winch
    // (cPlayerThink state 15, motion 0x73) and put her there. sh0e T10 (M8) puts the partner on the
    // lift's lower floor with ChPosSet 0x30000 after Demo 31: on the PC that didn't crank, that is its
    // own character, not the other player's puppet. So in such a tail the two subjects are swapped
    // while the script's controlled character (the runner's, or the other one after a skipped
    // character change) isn't this PC's controlled unit, and PlayerEventStart (which acts on the
    // thinks of both units) is skipped. A spectator's controlled unit is the other player's character:
    // nothing is swapped there (tr08 T11's PlayerEquip 0x30000 on the spectating guest, M6b).
    constexpr uint32_t kSubjectControlledBE = 0x20000, kSubjectPartnerBE = 0x30000;
    constexpr unsigned kOpPlayerEventStart = 0x9B;
    struct SubjectOpDef
    {
        int opcode;
        uintptr_t handler;
        const char* name;
    };
    constexpr SubjectOpDef kSubjectOps[] = {
        {0x4B, 0x57A1D0, "anim_WaitType"}, {0x97, 0x56B330, "CharAddY"},        {0x98, 0x56B4A0, "ChPosSet"},
        {0x9A, 0x56B7E0, "PlayerClimb_Pos"}, {0x9B, 0x56B990, "PlayerEventStart"}, {0x9D, 0x56C3D0, "PlayerEquip"},
        {0xA7, 0x56CDF0, "Player_AnimSet"}, {0xA8, 0x56CF30, "Player_AnimSet2"}, {0xA9, 0x56D080, "Player_Reset"},
        {0xAA, 0x56D160, "Player_Reset2"},  {0xAB, 0x56D240, "Player_Anim_SetSpeed"}, {0xAD, 0x56D3B0, "NeckRotation"},
        {0xAE, 0x56D510, "PlayerAddChild"}, {0xD1, 0x5700B0, "CorrectPos"},      {0xE7, 0x572120, "PlayerAnimPause"},
        {0x10A, 0x574020, "DispWeapon"},    {0x10B, 0x574100, "HideWeapon"},     {0x114, 0x5747E0, "CorrectPos2"},
        {0x119, 0x574C80, "MemoryWeapon"},  {0x11A, 0x574D10, "CompWeapon"},
        {::game::script::cEventCmd::kOpResetAccessary, ::game::script::cEventCmd::kResetAccessary, "ResetAccessary"},
        // M15: on the controlled character too (U4 subject first): sh06 T10 (zone) damages it, tr11 T3
        // climbs it onto the roof after the cable (a tail on the PC that didn't use the cable).
        {0xF6, 0x5731A0, "PlayerDamage"},   {0x99, 0x56B6E0, "PlayerClimb"},
    };
    constexpr size_t kSubjectOpCount = sizeof(kSubjectOps) / sizeof(kSubjectOps[0]);
    OpFn s_origSubject[kSubjectOpCount];

    // M15: a replay of the other player's PlayerAuto trigger (its zone or camera cut: sh06 T10's
    // PlayerDamage 0x20000, pl11 T11's PlayerClimb_Pos, the zone doors) is the other player's too:
    // its 0x20000 is the runner's character, so it is swapped the same way (tail = false).
    struct TailRunner
    {
        uint8_t* thread;
        uint16_t room;
        uint8_t index;
        uint8_t runner; // story::kRebecca / kBilly: the character whose player ran the trigger
        int32_t lastLogPc;
        bool tail;      // the rest of a directly played event's trigger (else a PlayerAuto replay)
    };
    std::vector<TailRunner> s_tailRunners;

    void NoteTailRunner(uint8_t* t, uint16_t room, uint8_t index, uint8_t runner, bool tail)
    {
        std::erase_if(s_tailRunners, [t](const TailRunner& r) { return r.thread == t || !LiveThreadMark(r.thread, r.room, r.index); });
        s_tailRunners.push_back({t, room, index, runner, -1, tail});
    }

    void ForgetTail(uint8_t* t)
    {
        if (t == nullptr)
            return;
        std::erase_if(s_tailRunners, [t](const TailRunner& r) { return r.thread == t; });
        std::erase_if(s_tailParamSlots, [t](const TailParamSlots& s) { return s.thread == t; });
    }

    TailRunner* TailRunnerOf(uint8_t* t)
    {
        for (size_t i = 0; i < s_tailRunners.size(); i++)
            if (s_tailRunners[i].thread == t)
            {
                if (LiveThreadMark(t, s_tailRunners[i].room, s_tailRunners[i].index))
                    return &s_tailRunners[i];
                s_tailRunners.erase(s_tailRunners.begin() + static_cast<std::ptrdiff_t>(i));
                return nullptr;
            }
        return nullptr;
    }

    // The character of a player unit (its vtable), or -1.
    int UnitChar(const ::game::chara::uPlayerBase* unit)
    {
        using ::game::chara::uPlayerBase;
        if (unit == nullptr)
            return -1;
        auto vt = ReadAt<uintptr_t>(unit, 0);
        if (vt == uPlayerBase::kBillyVtable || vt == uPlayerBase::kBillyDemoVtable)
            return story::kBilly;
        if (vt == uPlayerBase::kRebeccaVtable || vt == uPlayerBase::kRebeccaDemoVtable)
            return story::kRebecca;
        return -1;
    }

    uint32_t ReadBE32(const uint8_t* p) { return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3]; }
    void WriteBE32(uint8_t* p, uint32_t v)
    {
        p[0] = static_cast<uint8_t>(v >> 24);
        p[1] = static_cast<uint8_t>(v >> 16);
        p[2] = static_cast<uint8_t>(v >> 8);
        p[3] = static_cast<uint8_t>(v);
    }

    bool CarryOp(uint8_t* t);
    void RideOwnPlayer(int scriptRoom, bool attach, const char* code, int index);
    constexpr unsigned kOpPlayerAddChild = 0xAE;

    int SubjectOp(size_t i, uint8_t* t)
    {
        OpFn orig = s_origSubject[i];
        if (t == nullptr || !Active())
            return orig(t);
        // The other player's character attached to a room object by this PC's own action (object_mirror.h): its own PC
        // takes it along.
        if (kSubjectOps[i].opcode == static_cast<int>(kOpPlayerAddChild) && CarryOp(t))
            return 1;
        TailRunner* tr = TailRunnerOf(t);
        if (tr == nullptr)
        {
            // This PC's own run after its skipped CharChange2 (KeepOwn): the script's 0x20000 is the character it switched
            // to, the other player's (pl0c T4: ResetAccessary 0x20000 on the partner it attached to the lift reset the
            // presser's parts). That character's own PC resets it (RunPlayerAddChild, with the carry).
            if (kSubjectOps[i].opcode == ::game::script::cEventCmd::kOpResetAccessary && IsSwapped(t) && !IsReplayThread(t))
            {
                const uint8_t* script = ThreadAt(t)->mpScript;
                int32_t pc = ThreadAt(t)->mPc;
                if (script != nullptr && pc >= 0 && ReadBE32(script + pc + 2) == kSubjectControlledBE)
                {
                    uint16_t room;
                    uint8_t index;
                    ThreadTrigger(t, room, index);
                    char code[16];
                    RoomCode(room, code);
                    Log("coop: story: ResetAccessary 0x20000 in %s T%d skipped here: after the skipped character change it is the other "
                        "player's character, whose PC resets it",
                        code, index == story::kNoTrigger ? -1 : index);
                    AdvanceOp(t);
                    return 1;
                }
            }
            return orig(t);
        }
        uint8_t scriptChar = IsSwapped(t) ? static_cast<uint8_t>(tr->runner == story::kBilly ? story::kRebecca : story::kBilly) : tr->runner;
        int local = UnitChar(LocalUnit());
        if (local < 0 || local == scriptChar)
            return orig(t);
        auto script = ThreadAt(t)->mpScript;
        int32_t pc = ThreadAt(t)->mPc;
        if (script == nullptr)
            return orig(t);
        bool log = tr->lastLogPc != pc;
        tr->lastLogPc = pc;
        char code[16];
        RoomCode(tr->room, code);
        if (kSubjectOps[i].opcode == static_cast<int>(kOpPlayerEventStart))
        {
            int32_t n = static_cast<int32_t>(ReadBE32(script + pc + 2));
            if (log)
                Log("coop: story: PlayerEventStart %d in the %s of %s T%d skipped here: it poses %s, the other player's character", n,
                    tr->tail ? "rest" : "replay", code, tr->index, CharName(scriptChar));
            // Its PC poses that character now; this PC's puppet shows it once that PC's states arrive (EventProc 10).
            if (story::PoseMotion(n) != 0)
                s_pendingPose.Note(scriptChar, story::PoseMotion(n), s_localRoom, NowMs());
            AdvanceOp(t);
            return 1;
        }
        uint8_t* arg = script + pc + 2;
        uint32_t subject = ReadBE32(arg);
        if (subject != kSubjectControlledBE && subject != kSubjectPartnerBE)
            return orig(t);
        uint32_t swapped = subject == kSubjectControlledBE ? kSubjectPartnerBE : kSubjectControlledBE;
        if (log)
            Log("coop: story: %s 0x%X in the %s of %s T%d acts on 0x%X here (the script's controlled character is %s, the other player's)",
                kSubjectOps[i].name, subject, tr->tail ? "rest" : "replay", code, tr->index, swapped, CharName(scriptChar));
        // The op reads its subject from the script (0x57CCC0): put the other one there for the call.
        if (!enhanced::Guarded([&] { WriteBE32(arg, swapped); }))
            return orig(t);
        uint8_t attachType = arg[4];
        int r = orig(t);
        WriteBE32(arg, subject);
        if (kSubjectOps[i].opcode == static_cast<int>(kOpPlayerAddChild) && swapped == kSubjectControlledBE)
            RideOwnPlayer(ThreadAt(t)->mRoom, attachType != 0xFF, code, tr->index);
        return r;
    }

    template <size_t I>
    int __cdecl Hook_SubjectOp(uint8_t* t)
    {
        return SubjectOp(I, t);
    }

    // Open items day (16 Dec 2026): InRoomCheck 0x30000, room ("the partner is in that room": dm02 T5, dm09 T5, sh12 T4, the
    // doors into tr08 tr07 T2 / tr09 T1 / tr0f T1) read the partner's unit, here the other player's puppet, which stays in this
    // PC's room (parked below the floor) while that player is elsewhere: never in the room the door leads to, always in this
    // one. dm09's door into dm0a reset flag 394 with the other player in dm0a. When the character asked about is the other
    // player's, the answer is that player's room (its last state); in the other player's replay or tail the script's partner
    // is this player's character, as the op reads it.
    OpFn s_origInRoomCheck;
    int __cdecl Hook_InRoomCheck(uint8_t* t)
    {
        int r = s_origInRoomCheck(t);
        if (t == nullptr || r != 1 || !Active())
            return r;
        const uint8_t* script = ThreadAt(t)->mpScript;
        int32_t pc = ThreadAt(t)->mPc - 10; // the op advanced: 2 + U4 + U4
        int local = UnitChar(LocalUnit());
        if (script == nullptr || pc < 0 || local < 0 || ReadBE32(script + pc) >> 16 != static_cast<uint32_t>(::game::script::cEventCmd::kOpInRoomCheck))
            return r;
        uint32_t subject = ReadBE32(script + pc + 2);
        int32_t room = static_cast<int32_t>(ReadBE32(script + pc + 6));
        if (subject != kSubjectControlledBE && subject != kSubjectPartnerBE)
            return r;
        TailRunner* tr = TailRunnerOf(t);
        auto other = [](int c) { return c == story::kBilly ? story::kRebecca : story::kBilly; };
        int scriptChar = tr != nullptr ? tr->runner : local;
        if (IsSwapped(t))
            scriptChar = other(scriptChar);
        int asked = subject == kSubjectControlledBE ? scriptChar : other(scriptChar);
        bool was = ThreadAt(t)->mResult != 0.0f;
        bool now = was;
        if (asked == local)
        {
            auto unit = LocalUnit();
            auto scene = unit != nullptr ? unit->mpScene : nullptr;
            if (scene == nullptr)
                return r;
            now = scene->mBaseRoom == room;
        }
        else
        {
            int remote = enhanced::coop::RemotePlayerListRoom();
            if (remote < 0)
                return r;
            now = remote == room;
        }
        ThreadAt(t)->mResult = now ? 1.0f : 0.0f;
        if (now != was)
        {
            uint16_t troom;
            uint8_t index;
            ThreadTrigger(t, troom, index);
            char code[16], in[16];
            RoomCode(troom, code);
            RoomCode(static_cast<uint16_t>(room), in);
            Log("coop: story: InRoomCheck 0x%X, %s in %s T%d: %s is %sin %s (%s); the unit here said %s", subject, in, code,
                index == story::kNoTrigger ? -1 : index, CharName(static_cast<uint8_t>(asked)), now ? "" : "not ", in,
                asked == local ? "this player's own room" : "the other player's last state", was ? "yes" : "no");
        }
        return r;
    }
    template <size_t... I>
    OpFn MakeSubjectHook(size_t i, std::index_sequence<I...>)
    {
        OpFn fns[] = {&Hook_SubjectOp<I>...};
        return fns[i];
    }

    // --- Room objects the other player's action moves (16 Dec 2026, object_mirror.h) ---------------------------
    // An Action trigger runs on the presser's PC only, and nothing sent the room objects its script moves: ch04
    // T9's bust, bt02 T6's lift, pl0b T3 / pl13 T4's turning wall, pl0b T4 / T6's and pl0c T4 / T5's lifts stayed
    // put on the other PC until that player came into the room again. After each object op of this PC's own
    // Action run (not a replay, nor a direct playback's tail: the other PC runs those itself) the object's state
    // goes to the other PC, which puts its unit there (ApplyObjectState).
    bool IsTailThread(uint8_t* t);
    enum class ObjectArgs : uint8_t
    {
        TypeId8,    // U1 type, U1 id
        TypeId8Nth, // U1 type, U1 id, U4 nth
        TypeId16,   // U2 type, U2 id
        TypeId16Nth // U2 type, U2 id, S4 nth
    };
    struct ObjectOpDef
    {
        int opcode;
        uintptr_t handler;
        ObjectArgs args;
        const char* name;
    };
    using EventCmd = ::game::script::cEventCmd;
    constexpr ObjectOpDef kObjectOps[] = {
        {EventCmd::kOpObjMove, EventCmd::kObjMove, ObjectArgs::TypeId8, "obj_move"},
        {EventCmd::kOpObjRotate, EventCmd::kObjRotate, ObjectArgs::TypeId8, "obj_rotate"},
        {EventCmd::kOpObjInvisibleType, EventCmd::kObjInvisibleType, ObjectArgs::TypeId8, "ObjInvisibleType"},
        {EventCmd::kOpObjVisibleType, EventCmd::kObjVisibleType, ObjectArgs::TypeId8, "ObjVisibleType"},
        {EventCmd::kOpObjInvisibleTypeNo, EventCmd::kObjInvisibleTypeNo, ObjectArgs::TypeId8Nth, "ObjInvisibleTypeNo"},
        {EventCmd::kOpObjVisibleTypeNo, EventCmd::kObjVisibleTypeNo, ObjectArgs::TypeId8Nth, "ObjVisibleTypeNo"},
        {EventCmd::kOpObjPosSet, EventCmd::kObjPosSet, ObjectArgs::TypeId16, "ObjPosSet"},
        {EventCmd::kOpObjPosSetOff, EventCmd::kObjPosSetOff, ObjectArgs::TypeId16Nth, "ObjPosSetOff"},
    };
    constexpr size_t kObjectOpCount = sizeof(kObjectOps) / sizeof(kObjectOps[0]);
    OpFn s_origObject[kObjectOpCount];
    constexpr uint8_t kArrangeObject = 112; // the room objects (doors, lifts, busts...); not the items or enemies
    constexpr uint32_t kHideScript = 0x2;   // setModelVisible's reason 1, the script's
    story::ObjectMirror s_objects;
    struct ObjectLog
    {
        uint16_t room;
        uint8_t id;
        uint8_t nth;
        uint32_t ms;
    };
    ObjectLog s_objectSendLog, s_objectApplyLog;
    // A run's summary, logged once its object has been still for kObjectRunEndMs: the states sent (or applied) and the last.
    struct ObjectRun
    {
        int count = 0;
        story::ObjectState last;
        uint32_t ms = 0;
    };
    ObjectRun s_objectsSent, s_objectsApplied;
    // Objects an own Action run touched, watched for kObjectWatchMs after its last op there: whatever moves them meanwhile
    // goes out too. ch04 T9's bust stops short of its end on the presser's PC (obj_move's steps scale with the frame
    // time) and the room's own setup (T17, a Local trigger, after the run's camera cut) snaps it there: only the watch
    // sent that.
    struct WatchedObject
    {
        int threadRoom;
        uint16_t room;
        uint8_t type, id, nth;
        bool byNth;
        uint32_t untilMs;
    };
    std::vector<WatchedObject> s_watchedObjects;
    constexpr uint32_t kObjectWatchMs = 1500;

    bool ReadObjectState(::game::chara::uCharaBase* unit, story::ObjectState& s)
    {
        if (unit == nullptr)
            return false;
        s.flags = (unit->mModelHide & 0x2) != 0 ? story::kObjectHidden : 0;
        std::memcpy(s.pos, unit->mPos, sizeof s.pos);
        std::memcpy(s.quat, unit->mQuat, sizeof s.quat);
        return true;
    }
    constexpr uint32_t kObjectRunEndMs = 500;
    void NoteObjectRun(ObjectRun& r, const story::ObjectState& s, uint32_t now)
    {
        r.count++;
        r.last = s;
        r.ms = now;
    }
    void EndObjectRuns(uint32_t now)
    {
        for (ObjectRun* r : {&s_objectsSent, &s_objectsApplied})
            if (r->count > 0 && now - r->ms >= kObjectRunEndMs)
            {
                Log("coop: story: object %u/%u: %d state(s) %s, the last at (%.0f, %.0f, %.0f)%s", r->last.type, r->last.id, r->count,
                    r == &s_objectsSent ? "sent to the other player" : "from the other player applied here", r->last.pos[0], r->last.pos[1], r->last.pos[2],
                    (r->last.flags & story::kObjectHidden) != 0 ? ", hidden" : "");
                r->count = 0;
            }
    }
    // Logs once per object and run (a gap of 2 s starts a new one).
    bool ObjectLogDue(ObjectLog& l, const story::ObjectState& s, uint32_t now)
    {
        bool due = l.room != s.room || l.id != s.id || l.nth != s.nth || now - l.ms > 2000;
        l = {s.room, s.id, s.nth, now};
        return due;
    }

    // The unit of the room scripts' arrange node (type, id), the nth one with byNth, in room `room` (a script
    // thread's room), or null.
    ::game::chara::uCharaBase* ObjectUnit(int room, uint8_t type, uint8_t id, uint8_t nth, bool byNth)
    {
        auto arrange = ::game::arrange::sArrange::m_instance;
        auto chara = ::game::chara::sGameChara::m_instance;
        if (arrange == nullptr || chara == nullptr || room < 0)
            return nullptr;
        int uid = byNth ? arrange->getUID_AreaTypeOffset(static_cast<uint32_t>(room), type, id, nth)
                        : arrange->getUID_AreaType(static_cast<uint32_t>(room), type, id);
        return uid >= 0 ? chara->getInfoUID(uid) : nullptr;
    }

    uint16_t ObjectRoomKey(int room)
    {
        int base = room >= 0 && room < sync::kRoomCount ? enhanced::BaseRoom(room) : -1;
        return static_cast<uint16_t>(base >= 0 && base < sync::kRoomCount ? base : room);
    }

    // The thread runs an Action trigger as this PC's own run.
    bool OwnActionRun(uint8_t* t, uint16_t& room, uint8_t& index)
    {
        auto trig = ::game::script::sEventScript::m_instance;
        if (trig == nullptr || !ThreadTrigger(t, room, index) || room == sync::kNoRoom || index == story::kNoTrigger)
            return false;
        if (IsReplayThread(t) || IsTailThread(t))
            return false;
        auto rec = trig->getTrigInfo(room, index);
        return rec != nullptr && rec->mType < story::kTriggerTypeCount &&
               s_story->Triggers().Classify(room, index, static_cast<uint8_t>(rec->mType), rec->mSubject) == story::TriggerClass::Action;
    }

    // The sender: an own Action run attached the other player's character to this object (pl01 T7's lift with the partner
    // on it). The script's attach and detach of the partner (the other player's puppet here) are skipped: the puppet's
    // position comes from its own PC, which attaches its player instead (ApplyObjectState).
    struct Carry
    {
        bool active = false;
        int threadRoom = -1;
        uint16_t room = sync::kNoRoom;
        uint8_t type = 0, id = 0;
        uint8_t* thread = nullptr; // the sender's run (its trigger: trigRoom / index)
        uint16_t trigRoom = sync::kNoRoom;
        uint8_t index = 0;
    };
    Carry s_carry;   // this PC's run carries the other player on this object
    Carry s_carried; // this PC's player rides the other player's object
    uint32_t s_carriedMs = 0;
    constexpr uint32_t kCarryTimeoutMs = 30000; // a safety net: the sender's end always sends a state without the carry

    void AddCarryFlag(story::ObjectState& s)
    {
        if (s_carry.active && s_carry.room == s.room && s_carry.type == s.type && s_carry.id == s.id && s.nth == 0)
            s.flags |= story::kObjectCarriesOther;
    }

    // The object's state now goes to the other PC (and the object is watched for kObjectWatchMs).
    bool NoteObject(int threadRoom, uint8_t type, uint8_t id, uint8_t nth, bool byNth, story::ObjectState& s)
    {
        s.room = ObjectRoomKey(threadRoom);
        s.type = type;
        s.id = id;
        s.nth = nth;
        if (!ReadObjectState(ObjectUnit(threadRoom, type, id, nth, byNth), s))
            return false;
        AddCarryFlag(s);
        s_objects.OnLocalChange(s);
        uint32_t until = NowMs() + kObjectWatchMs;
        bool watched = false;
        for (auto& w : s_watchedObjects)
            if (w.room == s.room && w.type == s.type && w.id == s.id && w.nth == s.nth)
            {
                w.untilMs = until;
                watched = true;
            }
        if (!watched)
            s_watchedObjects.push_back({threadRoom, s.room, s.type, s.id, s.nth, byNth, until});
        return true;
    }

    // The run played an event: the other PC, in this room, played it too and runs the rest of the run itself (a tail),
    // object ops and the attach of its own player included (sh0e T10: Demo 31, then the lift down with Rebecca on it).
    bool RunPlayedEvent(uint8_t* t)
    {
        auto o = OrdinalOf(t);
        return o != nullptr && o->count > 0;
    }

    // PlayerAddChild 0x30000 in this PC's own Action run attaches the other player's puppet, whose position comes from
    // its own PC: skipped. Before the run's first event this PC notes the carry (attach) or ends it (detach, type 255);
    // after it the other PC's tail attaches its player itself. False: not such an op (the original runs).
    bool CarryOp(uint8_t* t)
    {
        const uint8_t* script = ThreadAt(t)->mpScript;
        int32_t pc = ThreadAt(t)->mPc;
        uint16_t room;
        uint8_t index;
        if (script == nullptr || pc < 0)
            return false;
        // After a skipped CharChange2 (KeepOwn) the script's 0x20000 is the partner it switched to (pl0c T4: the
        // partner on the lift rides it while the presser stays).
        uint32_t subject = ReadBE32(script + pc + 2);
        if (IsSwapped(t))
            subject = subject == kSubjectControlledBE ? kSubjectPartnerBE : subject == kSubjectPartnerBE ? kSubjectControlledBE : subject;
        if (subject != kSubjectPartnerBE || !OwnActionRun(t, room, index))
            return false;
        uint8_t type = script[pc + 6], id = script[pc + 7];
        int threadRoom = ThreadAt(t)->mRoom;
        char code[16];
        RoomCode(room, code);
        if (RunPlayedEvent(t))
        {
            Log("coop: story: %s T%d %s the other player's character %s object %u/%u: skipped here, the rest of the run on its PC does it", code,
                index, type == 0xFF ? "lets" : "attaches", type == 0xFF ? "off its" : "to", type, id);
            AdvanceOp(t);
            return true;
        }
        bool done = enhanced::Guarded([&]
        {
            story::ObjectState s;
            if (type == 0xFF)
            {
                if (!s_carry.active)
                    return; // the attach was never noted (no such object): nothing to end
                Carry c = s_carry;
                s_carry.active = false;
                NoteObject(c.threadRoom, c.type, c.id, 0, false, s); // the same state without the carry: the other PC lets go
                Log("coop: story: %s T%d lets the other player's character off object %u/%u: its PC lets its player go", code, index, c.type, c.id);
                return;
            }
            if (type != kArrangeObject || ObjectUnit(threadRoom, type, id, 0, false) == nullptr)
                return;
            s_carry = {true, threadRoom, ObjectRoomKey(threadRoom), type, id, t, room, index};
            NoteObject(threadRoom, type, id, 0, false, s);
            Log("coop: story: %s T%d attaches the other player's character to object %u/%u: skipped here, its PC attaches its player", code,
                index, type, id);
        });
        if (!done)
            return false;
        if (type != 0xFF && !s_carry.active)
            Log("coop: story: %s T%d attaches the other player's character to %u/%u, not a room object here: skipped", code, index, type, id);
        AdvanceOp(t);
        return true;
    }

    // The receiver: runs one script op on a private thread of this PC's room scripts' room.
    constexpr unsigned kOpPlayerPause = 0x9E, kOpPlayerContinue = 0x9F;
    void RunScriptOp(int scriptRoom, const uint8_t (&op)[10])
    {
        ::game::script::EV_CONTEXT thread = {};
        alignas(4) uint8_t script[16] = {};
        std::memcpy(script, op, sizeof op);
        thread.mpScript = script;
        thread.mPc = 0;
        thread.mRoom = scriptRoom;
        unsigned opcode = (static_cast<unsigned>(script[0]) << 8) | script[1];
        enhanced::Guarded([&] { ::game::script::sEventScript::sOps[opcode].mpHandler(&thread); });
    }
    // PlayerAddChild 0x20000 on this PC's player (to object type / id; type 255 lets go). The ride pauses the player, as
    // the run's PlayerPause does the riders on the presser's PC (in single-player the partner too): a player attached to a
    // moving object and still walking fell through the floor (pl01 T7, Billy at y -3012).
    void RunPlayerAddChild(int scriptRoom, uint8_t type, uint8_t id)
    {
        bool attach = type != 0xFF;
        if (!attach)
            RunScriptOp(scriptRoom, {0x00, static_cast<uint8_t>(kOpPlayerContinue)});
        RunScriptOp(scriptRoom, {0x00, static_cast<uint8_t>(kOpPlayerAddChild), 0x00, 0x02, 0x00, 0x00, type, id, 0xFF, 0xFF});
        // The script resets the rider's parts after each attach and detach (pl0c T4: ResetAccessary 0x20000 after its
        // character change; sh0e T10: ResetAccessary 0x30000).
        constexpr int kReset = ::game::script::cEventCmd::kOpResetAccessary;
        RunScriptOp(scriptRoom, {static_cast<uint8_t>(kReset >> 8), static_cast<uint8_t>(kReset & 0xFF), 0x00, 0x02, 0x00, 0x00});
        auto local = LocalUnit();
        if (attach && local != nullptr && local->mpParent != nullptr)
            RunScriptOp(scriptRoom, {0x00, static_cast<uint8_t>(kOpPlayerPause)});
    }
    // The rest of the other player's run attached this PC's player to a room object (sh0e T10: Rebecca on the lift
    // Billy cranks; in single-player the partner is frozen before Demo 31, in the part only the presser's PC runs):
    // paused while attached, as RunPlayerAddChild does. Unpaused when the rest lets it go.
    bool s_tailRide = false;
    void RideOwnPlayer(int scriptRoom, bool attach, const char* code, int index)
    {
        auto local = LocalUnit();
        if (attach && local != nullptr && local->mpParent != nullptr && !s_tailRide)
        {
            s_tailRide = true;
            RunScriptOp(scriptRoom, {0x00, static_cast<uint8_t>(kOpPlayerPause)});
            Log("coop: story: %s T%d attached this player to a room object: paused while it rides", code, index);
        }
        else if (!attach && s_tailRide)
        {
            s_tailRide = false;
            RunScriptOp(scriptRoom, {0x00, static_cast<uint8_t>(kOpPlayerContinue)});
            Log("coop: story: %s T%d let this player off its room object: unpaused", code, index);
        }
    }

    void ReleaseCarried(const char* why)
    {
        if (!s_carried.active)
            return;
        s_carried.active = false;
        auto local = LocalUnit();
        if (local == nullptr)
            return; // the unit is gone (a room or title change)
        if (local->mpParent != nullptr)
            RunPlayerAddChild(s_carried.threadRoom, 0xFF, 0);
        else
            RunScriptOp(s_carried.threadRoom, {0x00, static_cast<uint8_t>(kOpPlayerContinue)});
        Log("coop: story: this player gets off object %u/%u (%s)", s_carried.type, s_carried.id, why);
    }

    bool IsPuzzleObject(int scriptRoom, uint32_t type, uint32_t id);
    // A room object that a room load puts back (kPuzzleObjects) moved by this PC's own run of any trigger (not a replay
    // or a tail): sh1d T17 (RoomAuto, run by the room owner) lowers the cage once Billy lets go of the winch. T17 starts
    // again every frame while flag 185 is set, and its start goes to the other PC at most once per trigger window, so
    // the other PC didn't replay the run that dropped it: its cage stayed up with flag 185 clear.
    bool OwnPuzzleRun(uint8_t* t, uint16_t& room, uint8_t& index, uint32_t type, uint32_t id)
    {
        return ThreadTrigger(t, room, index) && room != sync::kNoRoom && !IsReplayThread(t) && !IsTailThread(t) &&
               IsPuzzleObject(ThreadAt(t)->mRoom, type, id);
    }

    int ObjectOp(size_t i, uint8_t* t)
    {
        OpFn orig = s_origObject[i];
        if (t == nullptr || !Active())
            return orig(t);
        const uint8_t* script = ThreadAt(t)->mpScript;
        int32_t pc = ThreadAt(t)->mPc;
        uint16_t room;
        uint8_t index;
        if (script == nullptr || pc < 0)
            return orig(t);
        const ObjectOpDef& d = kObjectOps[i];
        const uint8_t* a = script + pc + 2;
        uint32_t type = 0, id = 0, nth = 0;
        bool byNth = d.args == ObjectArgs::TypeId8Nth || d.args == ObjectArgs::TypeId16Nth;
        if (d.args == ObjectArgs::TypeId8 || d.args == ObjectArgs::TypeId8Nth)
        {
            type = a[0];
            id = a[1];
            if (byNth)
                nth = ReadBE32(a + 2);
        }
        else
        {
            type = (uint32_t{a[0]} << 8) | a[1];
            id = (uint32_t{a[2]} << 8) | a[3];
            if (byNth)
                nth = ReadBE32(a + 4);
        }
        bool action = OwnActionRun(t, room, index);
        if (!action && !OwnPuzzleRun(t, room, index, type, id))
            return orig(t);
        if (action && RunPlayedEvent(t))
            return orig(t); // after an event the other PC's tail moves its own copy
        int threadRoom = ThreadAt(t)->mRoom;
        int r = orig(t);
        if (type != kArrangeObject || id > 0xFF || nth > 0xFF)
            return r;
        enhanced::Guarded([&]
        {
            story::ObjectState s;
            if (!NoteObject(threadRoom, static_cast<uint8_t>(type), static_cast<uint8_t>(id), static_cast<uint8_t>(nth), byNth, s))
                return;
            if (ObjectLogDue(s_objectSendLog, s, NowMs()))
            {
                char code[16];
                RoomCode(room, code);
                Log("coop: story: %s T%d (this player's %s) %s object %u/%u%s: its state goes to the other player (at (%.0f, %.0f, %.0f)%s)", code,
                    index, action ? "action" : "run", d.name, type, id, byNth ? " (nth)" : "", s.pos[0], s.pos[1], s.pos[2],
                    (s.flags & story::kObjectHidden) != 0 ? ", hidden" : "");
            }
        });
        return r;
    }

    template <size_t I>
    int __cdecl Hook_ObjectOp(uint8_t* t)
    {
        return ObjectOp(I, t);
    }
    template <size_t... I>
    OpFn MakeObjectHook(size_t i, std::index_sequence<I...>)
    {
        OpFn fns[] = {&Hook_ObjectOp<I>...};
        return fns[i];
    }

    // The watched objects' states now (the mirror sends only what changed); a watch ends kObjectWatchMs after its last op,
    // or when this player left that room.
    void WatchObjects(uint32_t now)
    {
        // A run that ended without letting the other player's character go (its thread was stopped) ends the carry too.
        if (s_carry.active && !LiveThreadMark(s_carry.thread, s_carry.trigRoom, s_carry.index))
        {
            s_carry.active = false;
            story::ObjectState s;
            NoteObject(s_carry.threadRoom, s_carry.type, s_carry.id, 0, false, s);
            Log("coop: story: the run that carried the other player's character on object %u/%u ended: its PC lets its player go", s_carry.type, s_carry.id);
        }
        if (s_watchedObjects.empty())
            return;
        auto local = LocalUnit();
        int scriptRoom = local != nullptr && local->mpScene != nullptr ? local->mpScene->mBaseRoom : -1;
        std::erase_if(s_watchedObjects, [&](const WatchedObject& w) { return static_cast<int32_t>(now - w.untilMs) > 0 || w.threadRoom != scriptRoom; });

        for (const auto& w : s_watchedObjects)
            enhanced::Guarded([&]
            {
                story::ObjectState s;
                s.room = w.room;
                s.type = w.type;
                s.id = w.id;
                s.nth = w.nth;
                if (ReadObjectState(ObjectUnit(w.threadRoom, w.type, w.id, w.nth, w.byNth), s))
                {
                    AddCarryFlag(s);
                    s_objects.OnLocalChange(s);
                }
            });
    }
    // A crate this player pushes (uPlayerBase::mpHeld, setPushObst 0x5175C0; resetPushObst 0x516600 clears it): its
    // state goes to the other PC like an Action run's object, once it moved, and for kPushTailMs after the player let
    // go (its last slide). The pushes before 16 Dec 2026 moved it on this PC only. pl18's valve (held too) is not a crate.
    struct PushedCrate
    {
        bool active = false;
        int threadRoom = -1;
        story::ObjectState key;
        float start[3] = {};
        bool moved = false;
        uint32_t heldMs = 0;
        bool waitLogged = false;
    };
    PushedCrate s_pushed;
    const void* s_heldNotObject = nullptr; // the last held unit that is no room object (looked up once)
    story::ObjectState s_pushApplied; // the last state of the other player's applied here (not this player's push)
    story::PushArbiter s_pushArbiter;
    constexpr uint32_t kPushTailMs = 500;
    // The crates pushed in this player's room since it came in (its own pushes and the other player's applied here),
    // sent again kRoomCratesDelayMs after the other player comes into the room (its load put them back at the start).
    std::vector<story::ObjectState> s_roomCrates;
    int32_t s_puzzleRunPc = -1;            // the last press logged (its thread and op)
    uint8_t* s_puzzleRunThread = nullptr;
    uint16_t s_roomCratesRoom = sync::kNoRoom;
    bool s_peerHere = false;
    uint32_t s_roomCratesDueMs = 0;
    bool s_roomCratesDue = false;
    constexpr uint32_t kRoomCratesDelayMs = 1000;

    void NoteRoomCrate(const story::ObjectState& s)
    {
        for (auto& c : s_roomCrates)
            if (c.SameObject(s))
            {
                c = s;
                return;
            }
        s_roomCrates.push_back(s);
    }

    // --- Room objects a room load puts back: dm0a's fences, sh1d's cage (16 Dec 2026 session, items 22 and 16) --------
    // dm0a (the B.O.W. arena) has seven fences, room objects 112/117 nth 0..6. The panel (T6, an Action: mes 1, then
    // EventProcWait 4 / 5 / 6 = sakuRed / sakuBlue / sakuGreen, 0x584B60 / 0x584300 / 0x584740) flips a set of them:
    // sakuGet (0x584620) rebuilds the low 7 bits of the mask at sEventScript +0x46 from the fences' heights (bit set:
    // up, local Y -170; clear: down, -390), XORs 0x2F / 0x75 / 0x5A in, and sakuMove (0x5849E0) moves each fence 2 a
    // frame (x the frame time) to its bit's height while sakuShow (0x584CF0) cuts the camera. On entry T14 sets them up
    // while flag 394 is clear: sakuInit (EventProc 3, 0x5847D0: mask 0xC7, fences 3-5 down) or, after the puzzle
    // (flag 206), sakuEnd (EventProc 11, 0x584390: all down). So the fences' heights are the whole puzzle state; the
    // next press reads them back.
    // In co-op T6 runs on the presser's PC only (an Action), so the other PC's fences never moved: each player saw
    // (and collided with) other fences. Now the presser's PC sends the seven fences' states (ObjectState, as an
    // Action run's object ops; the other PC puts its units there) after every frame of its press, and a player who
    // was already in the room sends them again a second after the other comes in: that player's T14 leaves the fences
    // where its room load put them while flag 394 says the room is in use. Only the resident sends then, so two
    // players coming in together don't swap their fences (both come from the same room load and T14 then).
    // sh1d's cage (112/101) is up only because Demo 38 left it there (Billy's winch, flag 185): a room load puts it
    // down (Y 1008) whatever the flag says. Rebecca coming back into sh1d while Billy held the winch had it down (and
    // couldn't reach the Facility Key) while Billy's PC, which never reloaded the room, had it up (Y 1208). The winch's
    // handle (112/102, obj_rotate in T8) likewise. The resident sends both too.
    constexpr uint16_t kNoProc = 0xFFFF;
    struct PuzzleObjects
    {
        uint16_t room; // base room
        uint8_t type, id, count;
        uint16_t procs[3]; // the EventProcWait ids that move them (kNoProc: none)
    };
    constexpr PuzzleObjects kPuzzleObjects[] = {
        {story::rooms::dm0a, kArrangeObject, 117, 7, {4, 5, 6}},
        {story::rooms::sh1d, kArrangeObject, 101, 1, {kNoProc, kNoProc, kNoProc}},
        {story::rooms::sh1d, kArrangeObject, 102, 1, {kNoProc, kNoProc, kNoProc}},
    };
    constexpr uint32_t kPuzzleResidentMs = 1500; // in the room this long when the other came in: this PC resends
    uint32_t s_roomSinceMs = 0;                  // when this player came into s_roomCratesRoom
    bool s_puzzleResendDue = false;

    bool IsPuzzleObject(int scriptRoom, uint32_t type, uint32_t id)
    {
        uint16_t key = ObjectRoomKey(scriptRoom);
        for (const auto& p : kPuzzleObjects)
            if (p.room == key && p.type == type && p.id == id)
                return true;
        return false;
    }

    bool IsPuzzleProc(uint8_t* t, uint16_t proc)
    {
        uint16_t key = ObjectRoomKey(ThreadAt(t)->mRoom);
        for (const auto& p : kPuzzleObjects)
            if (p.room == key && proc != kNoProc && std::find(std::begin(p.procs), std::end(p.procs), proc) != std::end(p.procs))
                return true;
        return false;
    }

    // The puzzle objects of room `scriptRoom` (this PC's room scripts' room) go to the other PC if they changed (force:
    // all of them, again); with `proc`, only those that proc moves. Returns how many were read.
    int NotePuzzleObjects(int scriptRoom, bool force, uint16_t proc = kNoProc)
    {
        uint16_t key = ObjectRoomKey(scriptRoom);
        int n = 0;
        for (const auto& p : kPuzzleObjects)
        {
            if (p.room != key || (proc != kNoProc && std::find(std::begin(p.procs), std::end(p.procs), proc) == std::end(p.procs)))
                continue;
            for (uint8_t nth = 0; nth < p.count; nth++)
            {
                story::ObjectState s;
                s.room = key;
                s.type = p.type;
                s.id = p.id;
                s.nth = nth;
                if (!ReadObjectState(ObjectUnit(scriptRoom, p.type, p.id, nth, true), s))
                    continue;
                s_objects.OnLocalChange(s, force);
                n++;
            }
        }
        return n;
    }

    // After each frame of this PC's press (T6's EventProcWait 4/5/6, an own Action run): the fences it moved.
    void SendPuzzleObjects(uint8_t* t, uint16_t proc)
    {
        uint16_t room;
        uint8_t index;
        if (!OwnActionRun(t, room, index))
            return;
        bool first = ThreadAt(t)->mPc != s_puzzleRunPc || t != s_puzzleRunThread;
        int n = enhanced::GuardedOr(0, [&] { return NotePuzzleObjects(ThreadAt(t)->mRoom, false, proc); });
        if (first)
        {
            s_puzzleRunPc = ThreadAt(t)->mPc;
            s_puzzleRunThread = t;
            char code[16];
            RoomCode(room, code);
            Log("coop: story: EventProcWait %u in %s T%d moves the room's puzzle objects: %d state(s) go to the other player while they move", proc, code,
                index, n);
        }
    }

    void ResendRoomCrates(uint32_t now)
    {
        if (s_localRoom != s_roomCratesRoom)
        {
            s_roomCrates.clear();
            s_roomCratesRoom = s_localRoom;
            s_roomCratesDue = false;
            s_roomSinceMs = now;
        }
        bool here = s_localRoom != sync::kNoRoom && s_peerRoom == s_localRoom;
        if (here && !s_peerHere)
        {
            s_roomCratesDue = true;
            s_roomCratesDueMs = now + kRoomCratesDelayMs;
            s_puzzleResendDue = now - s_roomSinceMs >= kPuzzleResidentMs;
        }
        s_peerHere = here;
        if (!here)
            s_roomCratesDue = false;
        if (!s_roomCratesDue || static_cast<int32_t>(now - s_roomCratesDueMs) < 0)
            return;
        s_roomCratesDue = false;
        for (const auto& c : s_roomCrates)
            s_objects.OnLocalChange(c, true);
        if (!s_roomCrates.empty())
            Log("coop: story: the other player came into this room: %u pushed crate(s) sent again", static_cast<unsigned>(s_roomCrates.size()));
        if (s_puzzleResendDue)
        {
            s_puzzleResendDue = false;
            auto local = LocalUnit();
            int scriptRoom = local != nullptr && local->mpScene != nullptr ? local->mpScene->mBaseRoom : -1;
            int n = enhanced::GuardedOr(0, [&] { return NotePuzzleObjects(scriptRoom, true); });
            if (n > 0)
            {
                char code[16];
                RoomCode(scriptRoom, code);
                Log("coop: story: the other player came into %s, where this player was: its %d puzzle object(s) sent again", code, n);
            }
        }
    }

    // The arrange id of a room object unit (type kArrangeObject) in room `room`, or -1.
    int ArrangeIdOf(int room, const ::game::chara::uCharaBase* unit)
    {
        for (int id = 0; id <= 0xFF; id++)
            if (ObjectUnit(room, kArrangeObject, static_cast<uint8_t>(id), 0, false) == unit)
                return id;
        return -1;
    }

    void WatchPush(uint32_t now)
    {
        s_pushArbiter.SetRole(IsHost());
        auto local = LocalUnit();
        int scriptRoom = local != nullptr && local->mpScene != nullptr ? local->mpScene->mBaseRoom : -1;
        ::game::chara::uCharaBase* held = local != nullptr && BaseRoomOfUnit(local) != kRoomPl18 ? local->mpHeld : nullptr;
        if (s_pushed.active && (scriptRoom != s_pushed.threadRoom || (held == nullptr && now - s_pushed.heldMs > kPushTailMs)))
            s_pushed.active = false;
        if (held == nullptr)
            s_heldNotObject = nullptr; // a later unit at that address may be a crate
        else
        {
            bool same = s_pushed.active && ObjectUnit(s_pushed.threadRoom, s_pushed.key.type, s_pushed.key.id, 0, false) == held;
            if (!same)
            {
                int id = scriptRoom >= 0 && held != s_heldNotObject ? ArrangeIdOf(scriptRoom, held) : -1;
                if (id >= 0)
                {
                    s_pushed = {};
                    s_pushed.active = true;
                    s_pushed.threadRoom = scriptRoom;
                    s_pushed.key.room = ObjectRoomKey(scriptRoom);
                    s_pushed.key.type = kArrangeObject;
                    s_pushed.key.id = static_cast<uint8_t>(id);
                    std::memcpy(s_pushed.start, held->mPos, sizeof s_pushed.start);
                }
                else
                {
                    s_heldNotObject = held;
                    held = nullptr; // not a room object
                }
            }
            if (held != nullptr)
                s_pushed.heldMs = now;
        }
        if (s_pushed.active)
            enhanced::Guarded([&]
            {
                story::ObjectState s = s_pushed.key;
                if (!ReadObjectState(ObjectUnit(s_pushed.threadRoom, s.type, s.id, 0, false), s))
                    return;
                if (s_pushApplied.SameObject(s) && std::memcmp(s.pos, s_pushApplied.pos, sizeof s.pos) == 0)
                    return; // where the other player's push put it
                if (!s_pushed.moved && std::memcmp(s.pos, s_pushed.start, sizeof s.pos) != 0)
                {
                    s_pushed.moved = true;
                    Log("coop: story: this player pushes object %u/%u from (%.0f, %.0f, %.0f): its state goes to the other player", s.type, s.id,
                        s_pushed.start[0], s_pushed.start[1], s_pushed.start[2]);
                }
                s.flags |= story::kObjectPushed;
                if (s_pushed.moved)
                {
                    s_objects.OnLocalChange(s);
                    NoteRoomCrate(s);
                }
            });
        // A player holding the crate without moving it (blocked: the other player's character, or the other's push from the
        // far side) doesn't claim it: the other player's states apply here meanwhile.
        s_pushArbiter.SetLocal(held != nullptr && s_pushed.active && s_pushed.moved ? &s_pushed.key : nullptr, now);
        story::ObjectState key;
        if (s_pushArbiter.ResendDue(now, key))
        {
            auto unit = ObjectUnit(scriptRoom, key.type, key.id, 0, false);
            if (scriptRoom >= 0 && ObjectRoomKey(scriptRoom) == key.room && ReadObjectState(unit, key))
            {
                key.flags |= story::kObjectPushed;
                NoteRoomCrate(key);
                s_objects.OnLocalChange(key, true);
                Log("coop: story: both players pushed object %u/%u: the host's crate at (%.0f, %.0f, %.0f) goes to the guest again", key.type,
                    key.id, key.pos[0], key.pos[1], key.pos[2]);
            }
        }
    }
    // A room object's state from the other player's action: put this PC's unit there if this player is in that room.
    // Its own scripts would find the unit with this PC's room scripts' room (the variant it shows).
    void ApplyObjectState(const story::ObjectState& s, uint32_t now)
    {
        auto local = LocalUnit();
        auto scene = local != nullptr ? local->mpScene : nullptr;
        int scriptRoom = scene != nullptr ? scene->mBaseRoom : -1;
        if (!s_pushArbiter.Accept(s, now))
        {
            if (!s_pushed.waitLogged)
            {
                s_pushed.waitLogged = true;
                Log("coop: story: object %u/%u: the other player's state waits (%s)", s.type, s.id,
                    s_pushArbiter.Pushing() ? "this player pushes it" : "the host just pushed it");
            }
            return;
        }
        bool due = ObjectLogDue(s_objectApplyLog, s, now);
        if (scriptRoom < 0 || ObjectRoomKey(scriptRoom) != s.room)
        {
            ReleaseCarried("the other player's object is in another room");
            if (due)
                Log("coop: story: the other player's action moved object %u/%u in room %u; not here (this player is in another room)", s.type, s.id, s.room);
            return;
        }
        auto unit = ObjectUnit(scriptRoom, s.type, s.id, s.nth, s.nth != 0);
        if (unit == nullptr)
        {
            if (due)
                Log("coop: story: the other player's action moved object %u/%u; no such unit here", s.type, s.id);
            return;
        }
        std::memcpy(unit->mPos, s.pos, sizeof s.pos);
        std::memcpy(unit->mQuat, s.quat, sizeof s.quat);
        NoteObjectRun(s_objectsApplied, s, now);
        s_pushApplied = s;
        if ((s.flags & story::kObjectPushed) != 0)
            NoteRoomCrate(s);
        bool hidden = (s.flags & story::kObjectHidden) != 0;
        if (hidden != ((unit->mModelHide & kHideScript) != 0))
            unit->setModelVisible(1, !hidden);
        // The other player's run carries this player on the object (it was in the script's zone there): this PC's
        // player rides it, as the partner does in single-player.
        bool carries = (s.flags & story::kObjectCarriesOther) != 0;
        bool same = s_carried.active && s_carried.type == s.type && s_carried.id == s.id;
        if (carries && same)
            s_carriedMs = now;
        else if (carries && local->mpParent == nullptr)
        {
            ReleaseCarried("another object carries it");
            RunPlayerAddChild(scriptRoom, s.type, s.id);
            if (local->mpParent == unit)
            {
                s_carried = {true, scriptRoom, s.room, s.type, s.id};
                s_carriedMs = now;
                Log("coop: story: the other player's action carries this player on object %u/%u: attached here", s.type, s.id);
            }
            else
                Log("coop: story: the other player's action carries this player on object %u/%u; attaching failed here", s.type, s.id);
        }
        else if (!carries && same)
            ReleaseCarried("the other player's run let it go");
        if (due)
        {
            char code[16];
            RoomCode(scriptRoom, code);
            Log("coop: story: the other player's action moved object %u/%u in %s: put at (%.0f, %.0f, %.0f)%s here", s.type, s.id, code, s.pos[0],
                s.pos[1], s.pos[2], hidden ? ", hidden" : "");
        }
    }

    // --- EventPhaseOut without its EventPhaseIn (M9) ----------------------------------------------------------
    // sRoomControl keeps a stack of phases: pushPhase (0x610E00 -> 0x60A340) pushes the current one
    // (+0xCC, or the pending +0xD0) at +0xD4 + depth*4 (depth +0xF4) and sets the pending phase; EventPhaseIn (0xA5)
    // requests 13 (Event) and EventPhaseOut (0xA6, 0x56CD10 -> 0x60A330) pops. The rest of the other
    // player's run starts at its event op and can skip the EventPhaseIn while it still has the
    // EventPhaseOut: dm02 T5 (split 7) has EventPhaseIn at 0x58C, before Movie 17, and EventPhaseOut at
    // 0x6AD, after Movie 18. The Billy PC's tail popped a phase it never pushed, and after the fall's T1
    // (EventPhaseIn, the map, EventPhaseOut) its room stayed in phase 13 with nothing to end it. In a
    // tail or a replay the op is skipped when no Event phase is current, pending or stacked.
    constexpr int kPhaseEvent = 13;
    constexpr int kPhaseMain = 1; // cRoomPhaseMain: the only phase that scans the room's triggers (0x6097E7)
    OpFn s_origEventPhaseOut;

    bool EventPhasePushed()
    {
        auto rc = ::game::room::sRoomControl::m_instance;
        if (rc == nullptr)
            return true;
        const auto& phases = rc->mPhases;
        if (phases.mPhase == kPhaseEvent || phases.mPending == kPhaseEvent)
            return true;
        int32_t depth = phases.mDepth;
        for (int32_t i = 0; i < depth && i < 8; i++)
            if (phases.mStack[i] == kPhaseEvent)
                return true;
        return depth < 0 || depth > 8; // unknown layout: let the op run
    }

    int __cdecl Hook_EventPhaseOut(uint8_t* t)
    {
        if (t != nullptr && Active() && (TailRunnerOf(t) != nullptr || IsReplayThread(t)) && !EventPhasePushed())
        {
            uint16_t room;
            uint8_t index;
            ThreadTrigger(t, room, index);
            char code[16];
            RoomCode(room, code);
            Log("coop: story: EventPhaseOut in %s T%d skipped here: its EventPhaseIn ran on the other PC only (no Event phase to end)", code, index);
            AdvanceOp(t);
            return 1;
        }
        return s_origEventPhaseOut(t);
    }

    // --- TimeAttack timer (M8) ----------------------------------------------------------------------------
    // The countdown is the script manager's (*0xDCBEBC) +0x2C (f32, 30 ticks a second, -1.0 stopped)
    // and +0x64 (mode; 1 = not drawn, 0x5BF070). The cond-18 trigger condition (0x5653C0, table
    // 0xD97368[18], cdecl(room, record) -> al) counts it down and fires the room's T0 (GameOver) when
    // it runs out; the up-cut panel (0x65D3E0) counts it down too and calls initGameOver (0x65DD58).
    constexpr int kCondTimer = 18;
    constexpr uintptr_t kTrigTimeOut = 0x5653C0;
    using CondFn = uint32_t(__cdecl*)(int room, void* record);
    CondFn s_origTimerCond;
    uint32_t s_timerSwallowLogMs;
    bool s_timerSwallowed;
    bool s_timerCondRan; // this frame (reset late)
    // The host counts the timer itself while its player is in a message (2), the inventory (5) or
    // the map (11): cRoomPhaseMain, and so cond 18, waits there, but in co-op the world doesn't.
    constexpr int kMenuPhases[] = {2, 5, 11};

    uint32_t s_menuCloseMs; // the host's timer ran out in a menu: when Esc was last pressed (0: not)
    uint32_t s_choiceShownMs; // the last frame this player's own script choice was on screen (ChoiceOp)

    bool TimerFollows() { return Active() && s_story->Timer().Follows(); }

    bool ReadTimer(float& ticks, uint8_t& mode)
    {
        auto trig = ::game::script::sEventScript::m_instance;
        if (trig == nullptr)
            return false;
        ticks = trig->mTimer;
        mode = static_cast<uint8_t>(trig->mTimerMode);
        return std::isfinite(ticks);
    }

    void WriteTimer(float ticks, uint8_t mode)
    {
        if (auto trig = ::game::script::sEventScript::m_instance)
        {
            trig->mTimer = ticks;
            trig->mTimerMode = mode;
        }
    }

    // m:ss.s for the log.
    const char* TimerText(float ticks, char (&out)[24])
    {
        story::FormatTimerTicks(ticks, out, sizeof(out));
        return out;
    }

    // The guest's timer never runs out by itself: only the host's ends the game (its T0 GameOver
    // reaches this PC through GameOverPolicy). Its cond 18 is swallowed and the timer put back.
    uint32_t __cdecl Hook_TrigTimeOut(int room, void* record)
    {
        uint32_t r = s_origTimerCond(room, record);
        s_timerCondRan = true;
        if ((r & 0xFF) == 0 || !TimerFollows())
            return r;
        if (auto trig = ::game::script::sEventScript::m_instance)
            trig->mTimer = story::TimerSync::kFloorTicks;
        s_timerSwallowed = true;
        uint32_t now = NowMs();
        if (now - s_timerSwallowLogMs >= 10000)
        {
            s_timerSwallowLogMs = now;
            char code[16];
            RoomCode(room, code);
            Log("coop: story: timer ran out here in %s: not a game over here; the host's timer decides", code);
        }
        return r & 0xFFFFFF00u;
    }

    // --- Partner zones that set a story flag (M8, story::kEitherCharacterZones) ------------------------
    // Cond 4 (0x564200, "subject inside b-zone p1") and cond 5 (0x564410, "subject in this room,
    // outside it"), cdecl(room, record) -> al, read the subject at record +0x0C. For the listed
    // triggers both characters are tested (the subject swapped for the call, then put back).
    constexpr uintptr_t kTrigOnSurf = 0x564200, kTrigNotOnSurf = 0x564410;
    CondFn s_origCondIn, s_origCondOut;
    uint32_t s_eitherZoneLogMs;

    uint32_t EitherZoneCond(uint8_t type, int room, void* record)
    {
        CondFn orig = type == 4 ? s_origCondIn : s_origCondOut;
        uint32_t r = orig(room, record);
        auto rec = static_cast<::game::script::sEventScript::Record*>(record);
        auto trig = ::game::script::sEventScript::m_instance;
        if (!Active() || s_origCondIn == nullptr || s_origCondOut == nullptr || rec == nullptr || trig == nullptr || room < 0 || room >= sync::kRoomCount ||
            rec->mSubject != story::kSubjectPartner)
            return r;
        uint8_t index = story::kNoTrigger;
        for (const auto& z : story::kEitherCharacterZones)
            if (z.room == room && trig->getTrigInfo(room, z.index) == rec)
                index = z.index;
        if (index == story::kNoTrigger)
            return r;
        bool partnerIn = (s_origCondIn(room, record) & 0xFF) != 0;
        rec->mSubject = story::kSubjectControlled;
        bool controlledIn = (s_origCondIn(room, record) & 0xFF) != 0;
        bool controlledOut = type == 5 && (s_origCondOut(room, record) & 0xFF) != 0;
        rec->mSubject = story::kSubjectPartner;
        bool v = story::EitherCharacterCondition(type, partnerIn, controlledIn, controlledOut);
        if (v != ((r & 0xFF) != 0))
        {
            uint32_t now = NowMs();
            if (now - s_eitherZoneLogMs >= 5000)
            {
                s_eitherZoneLogMs = now;
                char code[16];
                RoomCode(room, code);
                Log("coop: story: %s T%d (type %u on the partner): %s for either character (this player %s, the other %s)", code, index, type,
                    v ? "true" : "false", controlledIn ? "inside" : "outside", partnerIn ? "inside" : "outside");
            }
        }
        return (r & 0xFFFFFF00u) | (v ? 1u : 0u);
    }
    uint32_t __cdecl Hook_TrigOnSurf(int room, void* record) { return EitherZoneCond(4, room, record); }
    uint32_t __cdecl Hook_TrigNotOnSurf(int room, void* record) { return EitherZoneCond(5, room, record); }

    struct TimerLog
    {
        bool running = false;
        uint32_t lastMs = 0;
        uint32_t snaps = 0;
    };
    TimerLog s_timerLog;

    // Every frame (late, so also during events and the up-cut), after the story messages.
    void UpdateTimer(uint32_t now)
    {
        float ticks;
        uint8_t mode;
        if (!ReadTimer(ticks, mode))
        {
            s_apply.timerOps.clear();
            return;
        }
        auto& tm = s_story->Timer();
        char a[24], b[24];
        for (const auto& op : s_apply.timerOps)
        {
            story::TimerWrite w = tm.OnOp(op, ticks, mode);
            if (w.write)
            {
                WriteTimer(w.ticks, w.mode);
                ticks = w.ticks;
                mode = w.mode;
            }
            Log("coop: story: timer: the other player's script %s it (op %u): %s here", op.kind == story::TimerOpKind::Start ? "started" : "ended",
                op.seq, w.write ? (w.ticks >= 0.0f ? TimerText(w.ticks, a) : "stopped") : "no change (as the op)");
        }
        s_apply.timerOps.clear();
        bool running = ticks >= 0.0f;
        // This player in a menu: the timer goes on (cond 18 didn't run this frame). The host's runs
        // out there; the guest's stays at the floor (only the host's ends the game) and goes on
        // counting so it doesn't fall behind the host's and get snapped back several times a second.
        bool condRan = s_timerCondRan;
        s_timerCondRan = false;
        bool menuCounted = false;
        if (running && !condRan && (IsHost() || tm.Follows()))
        {
            auto rc = ::game::room::sRoomControl::m_instance;
            auto main = ::mt::sMain::mpInstance;
            int phase = rc != nullptr ? rc->mPhases.mPhase : -1;
            bool menu = false;
            for (int p : kMenuPhases)
                menu = menu || phase == p;
            float fps = main != nullptr ? main->mFps : 0.0f;
            float dt = main != nullptr ? main->mDelta : 0.0f;
            if (menu && fps > 1.0f)
            {
                float step = story::kTimerTicksPerSecond / fps * dt;
                float t = IsHost() ? story::TimerSync::CountInMenu(ticks, step)
                                   : story::TimerSync::CountInMenu(ticks, step, story::TimerSync::kFloorTicks);
                if (t != ticks)
                {
                    WriteTimer(t, mode);
                    ticks = t;
                    menuCounted = true;
                }
                // The host's timer ran out in a menu. In single-player the timer stands still in
                // menus (cond 18 runs only in cRoomPhaseMain), so it can't run out there; in co-op the
                // other player's world goes on. The room's cond-18 trigger (T0: GameOver, after
                // dm02's Demo 63 or pl18's Movie 39) runs only once the menu is closed, so the
                // inventory and the map are closed here with Esc, as the player would (once a second
                // until they are). Starting the game over inside the inventory instead (initGameOver
                // 0x5ADCA0, which the GameOver op calls) crashed its screen (0x522AF0 from 0x4DC917).
                // Open items day (16 Dec 2026): a message (phase 2) is closed too, with Enter, page by page, as the
                // player would (before, the other player waited at 0:00.01 until this one closed it). Not a choice
                // (Enter would answer it): a choice is left to the player, as in single-player.
                bool message = phase == 2 && now - s_choiceShownMs > 500;
                if (IsHost() && t <= story::TimerSync::kMenuFloorTicks && (phase == 5 || phase == 11 || message) && now - s_menuCloseMs >= 1000)
                {
                    if (s_menuCloseMs == 0)
                        Log("coop: story: timer: ran out while this player is in %s: closing it (%s) so the room's game over runs",
                            phase == 5 ? "the inventory" : phase == 11 ? "the map" : "a message", message ? "Enter" : "Esc");
                    s_menuCloseMs = now == 0 ? 1 : now;
                    s_escInjectUntil = now + kSkipPressMs;
                    s_escInjectEdges = 2;
                    s_injectKey = message ? kDikReturn : kDikEscape;
                    s_escInjectArmed = true;
                }
            }
        }
        if (!running)
            s_menuCloseMs = 0;
        static bool s_wasMenuCounted;
        if (menuCounted && !s_wasMenuCounted)
            Log("coop: story: timer: this player is in a menu; the timer goes on here (%s)", TimerText(ticks, a));
        s_wasMenuCounted = menuCounted;
        if (IsHost())
        {
            bool expired = s_timerLog.running && !running && tm.LastSent().ticks >= 0.0f &&
                           tm.LastSent().ticks <= story::TimerSync::kExpiryTicks + 10.0f;
            tm.HostStep(now, ticks, mode, s_out);
            if (running != s_timerLog.running)
                Log("coop: story: timer %s here (%s, mode %u); the other PC shows this one", running ? "started" : expired ? "ran out" : "stopped",
                    TimerText(ticks, a), mode);
            else if (running && now - s_timerLog.lastMs >= 5000)
            {
                s_timerLog.lastMs = now;
                Log("coop: story: timer %s here, %u states sent", TimerText(ticks, a), tm.GetStats().sent);
            }
        }
        else
        {
            tm.SetLatencyMs(static_cast<uint32_t>(net::RttMs() / 2.0f));
            // Half a frame of this PC on top (TimerSync::SetFrameLagMs): a state waits that long on average for the frame
            // that takes it in. Measured in game (Timer-Offset): no lag +0.47 ticks, a whole frame -0.41, half ~0.
            static uint32_t s_frameMs, s_lastFrameNow;
            uint32_t fdt = static_cast<uint32_t>(now - s_lastFrameNow);
            s_lastFrameNow = static_cast<uint32_t>(now);
            if (fdt >= 8 && fdt <= 50)
                s_frameMs = s_frameMs == 0 ? fdt : (s_frameMs * 7 + fdt) / 8;
            tm.SetFrameLagMs((s_frameMs != 0 ? s_frameMs : 17) / 2);
            story::TimerWrite w = tm.GuestStep(now, ticks, mode);
            if (w.write)
            {
                WriteTimer(w.ticks, w.mode);
                running = w.ticks >= 0.0f;
                if ((w.ticks < 0.0f) != (ticks < 0.0f))
                    Log("coop: story: timer %s here from the host's (%s)", running ? "started" : "stopped",
                        running ? TimerText(w.ticks, a) : (tm.LastState().Expired() ? "it ran out there" : "ended there"));
                ticks = w.ticks;
            }
            if (running && now - s_timerLog.lastMs >= 5000)
            {
                s_timerLog.lastMs = now;
                float est = 0.0f;
                bool haveEst = tm.Estimate(now, est);
                Log("coop: story: timer %s here, the host's %s (%u states, %u late, %u stale frames, %u corrections, offset %s%.3f s, slewed %.2f s, latency %.1f ms)%s",
                    TimerText(ticks, a), TimerText(tm.Expected(now), b), tm.GetStats().received, tm.GetStats().lateStates, tm.GetStats().staleFrames,
                    tm.GetStats().snaps, haveEst ? "" : "~",
                    est / story::kTimerTicksPerSecond, tm.GetStats().slewTicks / story::kTimerTicksPerSecond, net::RttMs() / 2.0f,
                    s_timerSwallowed ? "; ran out here, swallowed" : "");
                s_timerSwallowed = false;
            }
        }
        if (running && !s_timerLog.running)
            s_timerLog.lastMs = now;
        s_timerLog.running = running;
    }

    // --- Split ops ---------------------------------------------------------------------------------------

    void OnRolesChanged(const char* why);

    // A script that ends at a split op on this PC (the other character's PC goes on) would leave what
    // it paused before the op paused here: sh1d T15 (split 5) turns the scene off (scene_disp_off),
    // pauses the player and plays Demo 51 before CharChange2, and its scene_disp_on, PlayerContinue
    // and CheckBgChange (the room's flag-178 variant, sh2a) come after it. The Rebecca PC stayed on a
    // black screen in sh1d while the Billy PC went on in sh2a (M9). dm0b T5 (split 7) pauses the
    // player before its CharChange2 on the Billy PC. So the ops that undo a pause in the rest of the
    // script run here before the thread is freed: the straight run from the op, through jmp and ret
    // (the thread's own call stack), up to an exit, a door or a branch back. CheckBgChange takes
    // frames (it loads the variant's scene): it is pumped with no thread on the next playable frames.
    struct ResumeOpDef
    {
        unsigned opcode;
        unsigned runAs; // FadeIn_Wait waits on its thread: FadeIn (same F4 argument) starts the same fade
        const char* name;
    };
    constexpr ResumeOpDef kResumeOps[] = {
        {0xCC, 0xCC, "scene_disp_on"},   {0x9F, 0x9F, "PlayerContinue"},   {0xA1, 0xA1, "CharContinue"},       {0xA4, 0xA4, "EventTrigCont"},
        {0xF7, 0xF7, "EnablePad"},        {0x113, 0x113, "SceneEvalContinue"}, {0x116, 0x116, "ControlContinue"}, {0x4D, 0x4D, "anim_continue"},
        {0x124, 0x124, "anim_continueSub"}, {0xF3, 0xF3, "BgSeContinue"},  {0x54, 0x54, "cineout"},            {0x55, 0x55, "cineout2"},
        {0x8B, 0x8B, "FadeIn"},           {0x8C, 0x8B, "FadeIn_Wait"},      {0xA6, 0xA6, "EventPhaseOut"},
    };
    constexpr unsigned kOpJmpCode = 0x04, kOpCheckBgChange = 0x7D, kOpDoor = 0x38, kOpDoorCamera = 0x39, kOpDoorNoFade = 0xCD;
    constexpr uint32_t kEventPhaseBit = 0x4000; // EventPhaseIn sets it (and 0x2)
    constexpr uint32_t kSceneDispOff = 0x40;    // sGameInfo +0x50: evCmd_scene_disp_off (0x56FBD0) sets it; a room load clears it
    constexpr uint16_t kFlagVentBoost = 204;    // dm0b T5: Billy boosted Rebecca into the air vent (Billy-and-Rebecca-Splits #7)
    bool s_bgChangePending;
    uint32_t s_bgChangeSinceMs;
    int s_bgChangeRoom = -1; // the room it is for: a player who left it drops it

    // stopPc >= 0: only the ops before that pc (a reloaded run going on where the host's thread is).
    void ResumeAfterEnd(uint8_t* t, const char* roomCode, uint8_t trig, int32_t stopPc)
    {
        auto script = ThreadAt(t)->mpScript;
        int32_t pc = ThreadAt(t)->mPc;
        if (script == nullptr)
            return;
        int32_t depth = ThreadAt(t)->mCallDepth;
        int32_t stack[kMaxCallDepth] = {};
        for (int i = 0; i < depth && i < kMaxCallDepth; i++)
            stack[i] = ThreadAt(t)->mCallPc[i];
        struct Found
        {
            int32_t pc;
            const ResumeOpDef* def;
        };
        std::vector<Found> found;
        bool bgChange = false;
        int32_t size = OpSize(script, pc);
        if (size <= 0)
            return;
        pc += size;
        for (int n = 0; n < 512; n++)
        {
            if (stopPc >= 0 && pc >= stopPc)
                break;
            unsigned op = OpAt(script, pc);
            size = OpSize(script, pc);
            if (size <= 0 || op == kOpExit || op == kOpDoor || op == kOpDoorCamera || op == kOpDoorNoFade)
                break;
            if (op == kOpRet)
            {
                if (depth <= 0 || depth > kMaxCallDepth)
                    break;
                int32_t site = stack[--depth];
                int32_t s2 = OpSize(script, site);
                if (s2 <= 0)
                    break;
                pc = site + s2;
                continue;
            }
            if (op == kOpJmpCode && size >= 4)
            {
                int32_t to = (static_cast<int32_t>(script[pc + 2]) << 8) | script[pc + 3];
                if (to <= pc)
                    break; // a loop back
                pc = to;
                continue;
            }
            if (op == kOpCheckBgChange)
                bgChange = true;
            for (const auto& d : kResumeOps)
                if (d.opcode == op)
                {
                    bool already = false;
                    for (const auto& f : found)
                        already = already || f.def->opcode == op;
                    if (!already)
                        found.push_back({pc, &d});
                }
            pc += size;
        }
        auto gs = ::game::game_info::sGameInfo::m_instance;
        bool eventPhase = gs != nullptr && (gs->mFlags & kEventPhaseBit) != 0;
        char names[200] = "";
        size_t len = 0;
        int ran = 0;
        for (const auto& f : found)
        {
            if (f.def->opcode == 0xA6 && !eventPhase)
                continue;
            ThreadAt(t)->mPc = f.pc;
            ThreadAt(t)->mStep = 0;
            enhanced::Guarded([&] { ::game::script::sEventScript::sOps[f.def->runAs].mpHandler(ThreadAt(t)); });
            ran++;
            if (len + 24 < sizeof(names))
                len += static_cast<size_t>(std::snprintf(names + len, sizeof(names) - len, "%s%s", ran > 1 ? ", " : "", f.def->name));
        }
        if (bgChange)
        {
            s_bgChangePending = true;
            s_bgChangeSinceMs = NowMs();
            s_bgChangeRoom = BaseRoomOfUnit(LocalUnit());
        }
        if (ran > 0 || bgChange)
            Log("coop: story: %s T%d %s; from the rest of it ran here: %s%s%s", roomCode, trig == story::kNoTrigger ? -1 : trig,
                stopPc >= 0 ? "goes on where the host's run is" : "ends here", names, ran > 0 && bgChange ? ", " : "",
                bgChange ? "CheckBgChange (pumped)" : "");
    }

    // A script that ends here at a split op because this player starts to spectate (dm02 T5, the fall:
    // CharChange2 forces Billy) leaves the pauses it set before the op: CharPause / anim_stop (game-state
    // bit 0x1), SceneEvalPause (0x4), BgSePause (0x800), ControlPause (0x2000). In single-player the
    // other character's script undoes them (the fall's T1: CharContinue, ControlContinue,
    // SceneEvalContinue, anim_continue, BgSeContinue). That T1 runs on the other PC, in its room, and
    // isn't replayed here when this player is elsewhere, so Rebecca stayed frozen (bits 0x2801) after
    // the dm05 rescue gave her back. The continue ops of the bits still set run here on a private
    // thread (their handlers read their arguments from it), outside an event phase.
    void ResumeSpectatorPauses(int32_t threadRoom, const char* roomCode, uint8_t trig)
    {
        auto gs = ::game::game_info::sGameInfo::m_instance;
        if (gs == nullptr)
            return;
        uint32_t f = gs->mFlags;
        if (f & kEventPhaseBit)
            return;
        struct ContinueOp
        {
            uint32_t bit;
            uint8_t script[4]; // big-endian opcode, then its arguments
            const char* name;
        };
        static const ContinueOp kOps[] = {
            {0x1, {0x00, 0xA1}, "CharContinue"},     {0x1, {0x00, 0x4D}, "anim_continue"},       {0x4, {0x01, 0x13}, "SceneEvalContinue"},
            {0x800, {0x00, 0xF3, 0x01}, "BgSeContinue 1"}, {0x2000, {0x01, 0x16}, "ControlContinue"},
        };
        char names[160] = "";
        size_t len = 0;
        int ran = 0;
        for (const auto& c : kOps)
        {
            if (!(f & c.bit))
                continue;
            ::game::script::EV_CONTEXT thread = {};
            alignas(4) uint8_t script[8] = {};
            std::memcpy(script, c.script, sizeof(c.script));
            thread.mpScript = script;
            thread.mPc = 0;
            thread.mRoom = threadRoom; // anim_continue (0x57E040) works on the units of the thread's room
            unsigned op = (static_cast<unsigned>(script[0]) << 8) | script[1];
            enhanced::Guarded([&] { ::game::script::sEventScript::sOps[op].mpHandler(&thread); });
            ran++;
            if (len + 24 < sizeof(names))
                len += static_cast<size_t>(std::snprintf(names + len, sizeof(names) - len, "%s%s", ran > 1 ? ", " : "", c.name));
        }
        if (ran > 0)
            Log("coop: story: %s T%d ends here and this player spectates: the pauses it left (game-state 0x%X) undone as the other player's "
                "run does: %s (now 0x%X)",
                roomCode, trig == story::kNoTrigger ? -1 : trig, f, names, gs->mFlags);
    }

    // A replay or the rest (tail) of the other player's run is running here in room scripts' room oom.
    bool OtherPlayersRunHere(int room)
    {
        auto trig = ::game::script::sEventScript::m_instance;
        if (trig == nullptr)
            return false;
        auto threads = reinterpret_cast<uint8_t*>(trig->mThreads);
        for (int i = 0; i < ::game::script::sEventScript::kThreadCount; i++)
        {
            uint8_t* t = threads + static_cast<size_t>(i) * sizeof(::game::script::EV_CONTEXT);
            if (ThreadAt(t)->mActive != 0 && ThreadAt(t)->mRoom == room && (IsReplayThread(t) || IsTailThread(t)))
                return true;
        }
        return false;
    }

    // CheckBgChange from ResumeAfterEnd, on playable frames until the variant is in place (10 s at most).
    void PumpBgChange(uint32_t now)
    {
        if (!s_bgChangePending)
            return;
        auto local = LocalUnit();
        if (BaseRoomOfUnit(local) != s_bgChangeRoom)
        {
            s_bgChangePending = false;
            Log("coop: story: CheckBgChange dropped: this player left the room");
            return;
        }
        // In the writer's room: a replay or tail of its run swaps the room at its own CheckBgChange (after its
        // event); this one waits for it to end, and then finds the variant in place or puts it there.
        if (local != nullptr && local->mpScene != nullptr && OtherPlayersRunHere(local->mpScene->mBaseRoom))
        {
            s_bgChangeSinceMs = now;
            return;
        }
        // CheckBgChange reads the partner's scene (0x5695CF) with no null check. The partner slot keeps a
        // unit for a frame after it left its scene (the spectator's own SubDelete at the cable car, coop.cpp
        // DeleteOwnCharacter): the read faulted at 0x5695D4 (caught by the guard, every ch03 ride). Wait.
        auto partner = PartnerUnit();
        if (partner != nullptr && partner->mpScene == nullptr && now - s_bgChangeSinceMs <= 10000)
            return;
        int r = 0;
        if (now - s_bgChangeSinceMs <= 10000)
            enhanced::Guarded([&] { r = ::game::script::cEventCmd::evCmd_CheckBgChange(nullptr); });
        if (r != 0 || now - s_bgChangeSinceMs > 10000)
        {
            s_bgChangePending = false;
            char code[16];
            RoomCode(BaseRoomOfUnit(LocalUnit()), code);
            Log("coop: story: CheckBgChange %s (%s)", r != 0 ? "done" : "gave up after 10 s", code);
        }
    }

    // SubDelete (0x56FDD0, the ch03 cable car) moves the partner's arrange node into pl0f's spare node (type 5,
    // id 0xFF: getUID_AreaType 0x40FFC0) and writes through it with no check (0x56FF02). A second SubDelete in the
    // same arrange finds none: with flag 217 cleared but the arrange kept (the harness's re-arm in one game),
    // both games faulted there. Single-player and a load always bring the node back with the flag, so this
    // is a guard: without a spare node only the partner unit goes (as on the spectator's PC when the shared
    // state moved the node first, coop.cpp DeleteOwnCharacter) and the op ends.
    bool SubDeleteHasSpareNode()
    {
        auto arrange = ::game::arrange::sArrange::m_instance;
        if (arrange == nullptr || arrange->getUID_AreaType(0x9C, 5, 0xFF) >= 0)
            return true;
        auto partner = PartnerUnit();
        Log("coop: story: SubDelete: no free pl0f spare node in the arrange (used by an earlier SubDelete); %s",
            partner != nullptr ? "only the partner unit is deleted" : "no partner unit either");
        if (partner != nullptr && ::game::scene::sSceneInfo::m_instance != nullptr && ::game::chara::sGameChara::m_instance != nullptr)
            enhanced::Guarded([&]
            {
                ::game::scene::sSceneInfo::m_instance->leaveChara(partner);
                ::game::chara::sGameChara::m_instance->charDelete(partner);
            });
        return false;
    }

    int SplitOp(size_t i, uint8_t* t)
    {
        OpFn orig = s_origSplit[i];
        if (t == nullptr || !Active())
            return orig(t);
        const SplitHookDef& def = kSplitOps[i];
        uint16_t trigRoom;
        uint8_t trig;
        ThreadTrigger(t, trigRoom, trig);
        float pos[3] = {};
        float yaw = 0;
        if (auto local = LocalUnit())
        {
            for (int k = 0; k < 3; k++)
                pos[k] = local->mPos[k];
            float qy = local->mQuat[1], qw = local->mQuat[3];
            yaw = 2.0f * std::atan2(qy, qw);
        }
        uint16_t room = s_localRoom;
        story::SplitOutcome o = s_story->Splits().OnLocalOp(room, trig, def.op, GetFlag, pos, yaw, s_out);
        s_story->OnLocalSplitOp(room, trig, def.op, NowMs());
        if (o.pulled)
            s_story->Barrier().NotePulled(sync::Other(Self()), room, NowMs()); // its events here wait for the pulled player
        Flush();
        char code[16];
        RoomCode(room, code);
        static const char* const kAction[] = {"RunAsIs", "KeepOwn", "Skip", "SpectateBegin", "SpectateEnd", "PullOther", "BothPresent", "HostTimer", "EndBoth", "NotFollowing", "BothReady", "GatherHere"};
        unsigned a = static_cast<unsigned>(o.action);
        // SubMove: the partner is the other player's character. The op also puts the partner unit
        // into the room (tr0f T4 brings Billy in for the first time), so it runs whenever there is a
        // partner unit; the puppet is placed from the network again on the next frame.
        bool runSubMove = def.op == story::SplitOp::SubMove && PartnerUnit() != nullptr;
        // A trigger whose condition stays true runs its first ops every frame (tr00 T3's SubAreaCheck
        // after the brake split): the same line is logged once per 10 s.
        static struct
        {
            uint16_t room;
            uint8_t trig;
            uint8_t op;
            unsigned action;
            uint32_t ms;
        } s_lastSplitLog{sync::kNoRoom, 0, 0, 0, 0};
        uint32_t nowMs = NowMs();
        bool repeat = s_lastSplitLog.room == room && s_lastSplitLog.trig == trig && s_lastSplitLog.op == static_cast<uint8_t>(i) &&
                      s_lastSplitLog.action == a && nowMs - s_lastSplitLog.ms < 10000 && !o.rolesChanged && !o.pulled;
        if (!repeat)
        {
            s_lastSplitLog = {room, trig, static_cast<uint8_t>(i), a, nowMs};
            Log("coop: story: %s in %s T%d: %s%s%s%s%s", def.name, code, trig == story::kNoTrigger ? -1 : trig, a < std::size(kAction) ? kAction[a] : "?",
                o.runOriginal || runSubMove ? ", op runs" : ", op skipped", o.endScript ? ", script ends here" : "", o.pulled ? ", pulled the other player" : "",
                o.rolesChanged ? ", roles changed" : "");
        }
        if (o.rolesChanged)
            OnRolesChanged(def.name);
        // A together door's partner check (TogetherGate::Check): until both players actioned the door this player is
        // ready there (the op runs again next frame); cancelled, or taken through by the host's run, this copy of the
        // script ends here (no "too dangerous to go alone").
        if (o.action == story::CoopAction::BothReady && !IsReplayThread(t) && !IsTailThread(t))
        {
            const story::TogetherDoor* d = story::FindTogetherDoor(room, trig);
            bool ours = s_door.active && s_door.room == room && s_door.trigger == trig;
            // The other player went through this door first and pulls this one through it: this copy of the script
            // ends here (its own door would be a second room change on top of the pull's).
            if (d != nullptr && s_pull.has && s_pull.room == d->toRoom)
            {
                Log("coop: story: %s in %s T%d: the other player took this player through the door already (pulled): script ends here",
                    def.name, code, trig);
                ResumeAfterEnd(t, code, trig, -1);
                ThreadAt(t)->mActive = 0;
                if (ours)
                    EndDoorWait("pulled through the door");
                return 0;
            }
            if (o.result == 1 && ours)
                EndDoorWait("both actioned the door: through together");
            else if (o.result == 0 && d != nullptr && d->gate == story::TogetherGate::Check)
            {
                if (ours && (s_door.cancelled || s_door.through))
                {
                    Log("coop: story: %s in %s T%d: %s: script ends here", def.name, code, trig,
                        s_door.through ? "the other player's run takes this player through" : "cancelled");
                    ResumeAfterEnd(t, code, trig, -1);
                    ThreadAt(t)->mActive = 0;
                    EndDoorWait(s_door.through ? "the other player's run takes this player through (the pull comes)" : "cancelled: free to move");
                    return 0;
                }
                DoorAction(story::TogetherGate::Check, room, trig, 0);
                return 0;
            }
        }
        if (o.result >= 0)
        {
            ThreadAt(t)->mResult = static_cast<float>(o.result);
            AdvanceOp(t);
            return 1;
        }
        if (o.endScript)
        {
            // End this copy of the script: the thread slot is freed (0x57F6F0 takes a slot whose
            // first byte is 0). What it paused before the op is undone first.
            ResumeAfterEnd(t, code, trig, -1);
            if (o.rolesChanged && s_story->Splits().LocalSpectating())
                ResumeSpectatorPauses(ThreadAt(t)->mRoom, code, trig);
            ThreadAt(t)->mActive = 0;
            return 0;
        }
        if (!o.runOriginal && !runSubMove)
        {
            if (def.op == story::SplitOp::CharChange2 || def.op == story::SplitOp::CharChange)
                ToggleSwapped(t);
            AdvanceOp(t);
            return 1;
        }
        // A TimeAttack / TimeAttackEnd on the guest runs here at once and goes to the host, whose
        // timer is the real one. A replay too: its run can branch away from the host's by
        // PlayerCheck (dm05 T5 exits on the Rebecca PC and stops the timer on the Billy PC); the host
        // applies a start or a stop it already made as the op does, which changes nothing.
        bool timerOp = def.op == story::SplitOp::TimeAttack || def.op == story::SplitOp::TimeAttackEnd;
        if (timerOp && TimerFollows())
        {
            int32_t n = 0, k = 0;
            if (def.op == story::SplitOp::TimeAttack)
                ::game::script::cEventCmd::argLoad(ThreadAt(t), &n, &k);
            int r = orig(t);
            if (def.op == story::SplitOp::TimeAttack && (n <= 0 || n > static_cast<int32_t>(story::kTimerMaxTicks)))
                return r;
            s_story->Timer().OnLocalOp(def.op == story::SplitOp::TimeAttack ? story::TimerOpKind::Start : story::TimerOpKind::End, n,
                                       static_cast<uint8_t>(k), nowMs, s_out);
            Flush();
            char tt[24];
            Log("coop: story: timer: %s in %s T%d ran here (%s%s); sent to the host", def.name, code, trig == story::kNoTrigger ? -1 : trig,
                def.op == story::SplitOp::TimeAttack ? TimerText(static_cast<float>(n), tt) : "stop", IsReplayThread(t) ? ", a replay" : "");
            return r;
        }
        if (def.op == story::SplitOp::SubDelete)
        {
            if (!SubDeleteHasSpareNode())
            {
                AdvanceOp(t);
                return 1;
            }
            // The partner here is the other player's puppet, and its arrange node is still in the room list where
            // this PC last put it (a capture or a load), not where the unit is: single-player moves it with the
            // partner. SubDelete clears that node's type, which takes it out of the players' nodes and into its
            // room's hash, so that room differed from the other PC's for one resync (the resync audit: sh08 node 46,
            // room 0x2C here and 0x66 there; M6c: sh00 after the pl0f respawn). First into the room the unit is in.
            enhanced::coop::SyncFixPlayerNodes("SubDelete");
        }
        return orig(t);
    }

    template <size_t I>
    int __cdecl Hook_SplitOp(uint8_t* t)
    {
        return SplitOp(I, t);
    }
    template <size_t... I>
    OpFn MakeSplitHook(size_t i, std::index_sequence<I...>)
    {
        OpFn fns[] = {&Hook_SplitOp<I>...};
        return fns[i];
    }

    // --- M15: the other player's run on this PC ------------------------------------------------------------
    // A replay (or the rest of a directly played event's trigger) is this PC's copy of the other player's
    // run. What that run shows its player, or does to its player's character, isn't this player's:
    //   * a message waits for this player's key: on a spectator it isn't shown (a choice waits for the
    //     other player's answer, see ChoiceOp);
    //   * Sub (0x73, 0x568980: pushPhase 5, the item-get / select screen) is the runner's: not opened
    //     here (tr02 T6, the key by the body, opened the pickup screen on the spectating guest);
    //   * Sub_GetResult (0x78, 0x568E30: +0x30 = 0x5D74E0, what the screen gave) and UpCutProc (0x58,
    //     0x57B3C0: a close-up puzzle's result, +0x30 = -1 until it is done) are answered by the runner's
    //     PC (ChoiceResult, as a choice), so the copy takes the same branch;
    //   * a door (0x38 door, 0x39 door_camera, 0xCD door_no_fade_out) in a replay of the other player's
    //     zone trigger takes the controlled character through: tr0f T1 / tr08 T4 (the stairs, type 4
    //     on 0x20000) walked this player through after Billy joined ("it forced both of us");
    //   * a typewriter or the item box (save_point) isn't opened.
    bool PassiveHere() { return Active() && s_story->Splits().LocalSpectating(); }
    bool IsTailThread(uint8_t* t)
    {
        TailRunner* tr = TailRunnerOf(t);
        return tr != nullptr && tr->tail;
    }

    struct ShownLog
    {
        const uint8_t* thread;
        int32_t pc;
    };
    ShownLog s_lastShownLog;

    int SkipShown(uint8_t* t, uint16_t room, uint8_t trig, const char* op, const char* what)
    {
        int32_t pc = ThreadAt(t)->mPc;
        if (s_lastShownLog.thread != t || s_lastShownLog.pc != pc)
        {
            s_lastShownLog = {t, pc};
            char code[16];
            RoomCode(room, code);
            Log("coop: story: %s at 0x%X in the copy of %s T%d not shown here: %s of the other player's run (this player %s)", op, pc, code,
                trig == story::kNoTrigger ? -1 : trig, what, PassiveHere() ? "spectates" : "didn't run it");
        }
        ThreadAt(t)->mResult = 0.0f;
        AdvanceOp(t);
        return 1;
    }

    struct PlainOpDef
    {
        int opcode;
        uintptr_t handler;
        const char* name;
    };
    constexpr PlainOpDef kDoorOps[] = {{0x38, 0x579010, "door"}, {0x39, 0x5790D0, "door_camera"}, {0xCD, 0x56FD10, "door_no_fade_out"}};
    constexpr size_t kDoorOpCount = sizeof(kDoorOps) / sizeof(kDoorOps[0]);
    OpFn s_origDoor[kDoorOpCount];

    // This PC's own run of a together door's trigger reached its door (story::TogetherDoors): the other player goes
    // through it too, pulled into the same room through the same door, and that room's events wait for it.
    void PullThroughTogetherDoor(uint8_t* t, uint16_t room, uint8_t trig)
    {
        const story::TogetherDoor* d = story::FindTogetherDoor(room, trig);
        if (d == nullptr)
            return;
        static struct
        {
            const uint8_t* thread;
            uint32_t ms;
        } s_last{};
        uint32_t now = NowMs();
        if (s_last.thread == t && now - s_last.ms < 3000)
            return; // the op's first call again (it yielded at step 0)
        s_last = {t, now};
        EndDoorWait("the door goes");
        s_story->Splits().ClearDoorGo();
        char code[16], to[16];
        RoomCode(room, code);
        RoomCode(d->toRoom, to);
        if (!s_story->Splits().OnTogetherDoor(room, trig, s_out))
        {
            Log("coop: story: together door %s T%d into %s:%d: the other player is there already", code, trig, to, d->toEntry);
            return;
        }
        s_story->Barrier().NotePulled(sync::Other(Self()), d->toRoom, now);
        Flush();
        Log("coop: story: together door %s T%d: the other player goes through it too (pulled into %s:%d, door model %d); the events "
            "there wait for them",
            code, trig, to, d->toEntry, d->model);
    }

    int DoorOp(size_t i, uint8_t* t)
    {
        OpFn orig = s_origDoor[i];
        uint16_t room;
        uint8_t trig;
        if (t != nullptr && Active() && ThreadAt(t)->mStep == 0 && !IsReplayThread(t) && !IsTailThread(t) && ThreadTrigger(t, room, trig))
        {
            PullThroughTogetherDoor(t, room, trig);
            return orig(t);
        }
        if (t == nullptr || !Active() || ThreadAt(t)->mStep != 0 || !IsReplayThread(t) || IsTailThread(t) || !ThreadTrigger(t, room, trig))
            return orig(t);
        // A spectator's controlled unit is the other player's character: it goes through with it.
        int local = UnitChar(LocalUnit());
        if (local < 0 || local == PeerChar())
            return orig(t);
        char code[16];
        RoomCode(room, code);
        Log("coop: story: %s in the replay of %s T%d skipped here: it takes %s through, the other player's character (script ends)", kDoorOps[i].name,
            code, trig, CharName(PeerChar()));
        ResumeAfterEnd(t, code, trig, -1);
        ThreadAt(t)->mActive = 0;
        return 0;
    }
    template <size_t I>
    int __cdecl Hook_DoorOp(uint8_t* t)
    {
        return DoorOp(I, t);
    }
    template <size_t... I>
    OpFn MakeDoorHook(size_t i, std::index_sequence<I...>)
    {
        OpFn fns[] = {&Hook_DoorOp<I>...};
        return fns[i];
    }

    // --- The item screen of the other player's character (16 Dec 2026, ItemFetch) -------------------------------------
    // After a skipped CharChange2 (KeepOwn) the script's controlled character is the other player's. pl0c T4 / T5 (the
    // partner on the lift fetches item 76) and pl14 T4 (item 129 after Demo 113) then open the item screen, which in
    // single-player is the partner's, now controlled: the item went into the presser's bag. Now the presser's run skips
    // Sub_ReadyGet and Sub and sends ItemFetch; the other PC opens its own item screen for the item on a private script
    // thread (RunFetch) and answers with a ChoiceResult, which the presser's Sub_GetResult takes. The item goes into the
    // other player's own bag (an owner change: the bag sync carries it). If the run played an event, the other PC runs
    // the rest of it (a tail) and waits at its own Sub_GetResult: the presser's answer is sent on to it.
    struct FetchWait
    {
        uint8_t* thread = nullptr;
        uint16_t room = sync::kNoRoom;
        uint8_t index = story::kNoTrigger;
        uint32_t sinceMs = 0;
        bool tail = false; // the run played an event: the other PC's rest of it waits for this answer
    };
    FetchWait s_fetchWait;
    bool FetchWaits(uint8_t* t) { return t != nullptr && s_fetchWait.thread == t && LiveThreadMark(t, s_fetchWait.room, s_fetchWait.index); }

    OpFn s_origSubReadyGet;
    int __cdecl Hook_SubReadyGet(uint8_t* t)
    {
        uint16_t room;
        uint8_t index;
        if (t == nullptr || !Active() || !IsSwapped(t) || IsReplayThread(t) || !ThreadTrigger(t, room, index) || room == sync::kNoRoom ||
            index == story::kNoTrigger || !s_story->Choices().Connected())
            return s_origSubReadyGet(t);
        char code[16];
        RoomCode(room, code);
        auto& ta = s_story->Triggers();
        if (ta.RoomOf(sync::Other(Self())) != ta.RoomOf(Self()))
        {
            Log("coop: story: Sub_ReadyGet in %s T%d after the skipped character change: the other player isn't in this room; the "
                "item screen is this player's",
                code, index);
            return s_origSubReadyGet(t);
        }
        int32_t a = 0, b = 0;
        ::game::script::cEventCmd::argLoad(ThreadAt(t), &a, &b);
        story::ItemFetch m{room, index, static_cast<uint16_t>(a & 0xFFFF), static_cast<int16_t>(b & 0xFFFF)};
        if (m.item == 0 || m.item >= 256 || m.count <= 0)
            return s_origSubReadyGet(t);
        s_story->Choices().OnRemoteTrigger(room, index); // an older answer for this trigger isn't this one's
        story::Post(s_out, story::StoryMessage::ItemFetch, m);
        Flush();
        s_fetchWait = {t, room, index, NowMs(), RunPlayedEvent(t)};
        Log("coop: story: Sub_ReadyGet %u, %d in %s T%d after the skipped character change: the other player's character gets it; its "
            "item screen opens on its PC%s",
            m.item, m.count, code, index, s_fetchWait.tail ? " (the rest of this run there waits for its answer)" : "");
        AdvanceOp(t);
        return 1;
    }

    // The other PC's item screen for this player's character (an ItemFetch): Sub_ReadyGet, Sub and Sub_GetResult on a
    // private script thread, from the first playable frame; the answer goes back as a ChoiceResult.
    OpFn s_origResult[2];
    OpFn s_origSub;
    struct FetchRun
    {
        bool active = false;
        story::ItemFetch m;
        int stage = 0; // 0 wait for a playable frame, 1 Sub until it has pushed the screen, 2 Sub until it closed, 3 result
        uint32_t sinceMs = 0;
        ::game::script::EV_CONTEXT thread = {};
        alignas(4) uint8_t script[16] = {};
    };
    FetchRun s_fetchRun;
    constexpr uint32_t kFetchStartMaxMs = 30000;

    void AnswerFetch(const story::ItemFetch& m, int32_t answer, const char* why)
    {
        s_story->Choices().OnLocalAnswer(m.room, m.trigger, answer, s_out);
        Flush();
        char code[16];
        RoomCode(m.room, code);
        Log("coop: story: item %u for the other player's %s T%d: %d sent (%s)", m.item, code, m.trigger, answer, why);
    }

    void StartFetch(const story::ItemFetch& m, uint32_t now)
    {
        char code[16];
        RoomCode(m.room, code);
        auto local = LocalUnit();
        bool here = local != nullptr && local->mpScene != nullptr && enhanced::BaseRoom(local->mpScene->mBaseRoom) == enhanced::BaseRoom(m.room);
        if (s_fetchRun.active || !here || PassiveHere())
        {
            AnswerFetch(m, 0, s_fetchRun.active ? "another item screen of the other player's runs here" : !here ? "this player isn't in that room"
                                                                                                           : "this player spectates");
            return;
        }
        s_fetchRun = {};
        s_fetchRun.active = true;
        s_fetchRun.m = m;
        s_fetchRun.sinceMs = now;
        const uint8_t op[] = {0x00, static_cast<uint8_t>(::game::script::cEventCmd::kOpSubReadyGet), static_cast<uint8_t>(m.item >> 8),
                              static_cast<uint8_t>(m.item), static_cast<uint8_t>(static_cast<uint16_t>(m.count) >> 8), static_cast<uint8_t>(m.count),
                              0x00, static_cast<uint8_t>(::game::script::cEventCmd::kOpSub), 0x00,
                              static_cast<uint8_t>(::game::script::cEventCmd::kOpSubGetResult)};
        std::memcpy(s_fetchRun.script, op, sizeof op);
        s_fetchRun.thread.mpScript = s_fetchRun.script;
        s_fetchRun.thread.mTrigger = -1;
        s_fetchRun.thread.mRoom = local->mpScene->mBaseRoom;
        Log("coop: story: the other player's %s T%d gives this player's character item %u, %d: its item screen opens here", code, m.trigger, m.item,
            m.count);
    }

    void RunFetch(uint32_t now)
    {
        if (!s_fetchRun.active)
            return;
        auto& f = s_fetchRun;
        if (!Active())
        {
            f.active = false; // disconnected: the screen, if open, is the game's own now
            return;
        }
        auto* th = &f.thread;
        auto* t = reinterpret_cast<uint8_t*>(th);
        bool ok = enhanced::Guarded([&]
        {
            if (f.stage == 0)
            {
                if (!s_playableThisFrame)
                {
                    if (now - f.sinceMs > kFetchStartMaxMs)
                    {
                        f.active = false;
                        AnswerFetch(f.m, 0, "this player wasn't playable for 30 s");
                    }
                    return;
                }
                th->mPc = 0;
                s_origSubReadyGet(t); // prepares the screen's pickup; the pc goes to Sub
                th->mStep = 0;
                f.stage = 1;
            }
            if (f.stage == 1)
            {
                s_origSub(t); // pushes phase 5 at step 0 (unless the game state holds it)
                if (th->mStep != 0)
                    f.stage = 2;
                else if (now - f.sinceMs > kFetchStartMaxMs)
                {
                    f.active = false;
                    AnswerFetch(f.m, 0, "the item screen didn't open");
                }
                return;
            }
            if (f.stage == 2)
            {
                int32_t pc = th->mPc;
                if (s_origSub(t) == 0 && th->mPc == pc)
                    return; // the screen is open
                f.stage = 3;
            }
            th->mStep = 0;
            s_origResult[0](t); // Sub_GetResult: 1 taken
            f.active = false;
            AnswerFetch(f.m, static_cast<int32_t>(th->mResult), "this player's item screen");
        });
        if (!ok)
        {
            f.active = false;
            AnswerFetch(f.m, 0, "the item screen faulted");
        }
    }

    int __cdecl Hook_Sub(uint8_t* t)
    {
        uint16_t room;
        uint8_t trig;
        if (t != nullptr && Active() && FetchWaits(t))
        {
            AdvanceOp(t); // the other player's item screen (ItemFetch)
            return 1;
        }
        if (t != nullptr && Active() && ThreadAt(t)->mStep == 0 && IsReplayThread(t) && ThreadTrigger(t, room, trig))
            return SkipShown(t, room, trig, "Sub", "the item screen");
        return s_origSub(t);
    }

    // Ops whose result (+0x30) the runner's PC sends and a copy takes.
    constexpr PlainOpDef kResultOps[] = {{0x78, 0x568E30, "Sub_GetResult"}, {0x58, 0x57B3C0, "UpCutProc"}};
    constexpr size_t kResultOpCount = sizeof(kResultOps) / sizeof(kResultOps[0]);
    static_assert(kResultOpCount == sizeof(s_origResult) / sizeof(s_origResult[0]) && kResultOps[0].opcode == 0x78);
    const uint8_t* s_resultWaitThread;
    uint32_t s_resultWaitSinceMs;
    constexpr uint32_t kResultWaitMaxMs = 120000;

    int ResultOp(size_t i, uint8_t* t)
    {
        OpFn orig = s_origResult[i];
        uint16_t room;
        uint8_t trig;
        if (t == nullptr || !Active() || !ThreadTrigger(t, room, trig) || room == sync::kNoRoom || trig == story::kNoTrigger)
            return orig(t);
        auto& choices = s_story->Choices();
        char code[16];
        RoomCode(room, code);
        if (kResultOps[i].opcode == ::game::script::cEventCmd::kOpSubGetResult && FetchWaits(t))
        {
            // The other player's item screen (ItemFetch): its answer.
            uint32_t now = NowMs();
            int32_t answer = 0;
            auto& ta = s_story->Triggers();
            bool got = choices.TakeAnswer(room, trig, now, answer);
            const char* why = got ? nullptr
                              : !choices.Connected() ? "disconnected"
                              : ta.RoomOf(sync::Other(Self())) != ta.RoomOf(Self()) ? "the other player left the room"
                              : now - s_fetchWait.sinceMs > kResultWaitMaxMs ? "no answer in 120 s"
                                                                             : "";
            if (why != nullptr && why[0] == '\0')
                return 0;
            ThreadAt(t)->mResult = static_cast<float>(answer);
            AdvanceOp(t);
            if (got && s_fetchWait.tail)
                choices.OnLocalAnswer(room, trig, answer, s_out); // the rest of this run on the other PC takes it too
            Flush();
            Log("coop: story: Sub_GetResult in %s T%d: the other player's item screen gave %d after %u ms%s%s", code, trig, answer,
                now - s_fetchWait.sinceMs, why != nullptr ? "; not taken: " : "", why != nullptr ? why : "");
            s_fetchWait = {};
            return 1;
        }
        if (!IsReplayThread(t))
        {
            int r = orig(t);
            if (r == 1 && choices.Connected())
            {
                int32_t answer = static_cast<int32_t>(ThreadAt(t)->mResult);
                choices.OnLocalAnswer(room, trig, answer, s_out);
                Flush();
                Log("coop: story: %s in %s T%d: %d here; sent to the other player", kResultOps[i].name, code, trig, answer);
            }
            return r;
        }
        if (ThreadAt(t)->mStep != 0)
            return orig(t); // already running here (shouldn't happen in a copy)
        int32_t answer = 0;
        uint32_t now = NowMs();
        if (choices.TakeAnswer(room, trig, now, answer))
        {
            ThreadAt(t)->mResult = static_cast<float>(answer);
            AdvanceOp(t);
            Log("coop: story: %s in the copy of %s T%d: the other player's run gave %d (waited %u ms)", kResultOps[i].name, code, trig, answer,
                s_resultWaitThread == t ? now - s_resultWaitSinceMs : 0u);
            s_resultWaitThread = nullptr;
            return 1;
        }
        if (s_resultWaitThread != t)
        {
            s_resultWaitThread = t;
            s_resultWaitSinceMs = now;
            Log("coop: story: %s in the copy of %s T%d: waiting for the other player's result", kResultOps[i].name, code, trig);
            return 0;
        }
        if (now - s_resultWaitSinceMs > kResultWaitMaxMs)
        {
            s_resultWaitThread = nullptr;
            // Sub_GetResult reads this PC's screen state (nothing shown); UpCutProc would open the puzzle.
            if (kResultOps[i].opcode == 0x78 && !PassiveHere())
                return orig(t);
            Log("coop: story: %s in the copy of %s T%d: no result from the other player after %u s; 0 taken", kResultOps[i].name, code, trig,
                kResultWaitMaxMs / 1000);
            ThreadAt(t)->mResult = 0.0f;
            AdvanceOp(t);
            return 1;
        }
        return 0;
    }
    template <size_t I>
    int __cdecl Hook_ResultOp(uint8_t* t)
    {
        return ResultOp(I, t);
    }
    template <size_t... I>
    OpFn MakeResultHook(size_t i, std::index_sequence<I...>)
    {
        OpFn fns[] = {&Hook_ResultOp<I>...};
        return fns[i];
    }

    // M15 (bug 4a): an event waits for this PC (it is in the event's room, or the event needs it there)
    // while its player is in the inventory, the map or the pause menu: a replayed script can't reach the
    // op, a direct playback waits for a playable frame, and a pull's warp can't start. The menu is closed
    // (Esc, as the player would, once a second) so the event starts with both.
    uint32_t s_eventMenuCloseMs;
    uint32_t s_eventMenuSerial;

    void UpdateEventMenuClose(uint32_t now)
    {
        auto& b = s_story->Barrier();
        // A together door's pull waits for this player too (its warp can't start in a menu).
        bool pullWaits = s_pull.has && s_pull.warpPending && s_pull.entry != story::kNoEntry;
        if (!b.AwaitsLocal() && !pullWaits)
        {
            s_eventMenuCloseMs = 0;
            return;
        }
        auto rc = ::game::room::sRoomControl::m_instance;
        int phase = rc != nullptr ? rc->mPhases.mPhase : -1;
        // The pause menu: its state, not a pause mode (it is mode 6, not 3, which is the system-error freeze; and
        // under the co-op menu rule mode 6 can be off while it is open).
        auto pauseState = ::game::pause::sGamePause::m_instance;
        bool pauseMenu = pauseState != nullptr && pauseState->isMenuOpen();
        // Not a message (phase 2) or the typewriter's save screen (6): an Esc would answer a choice ("Use the key?" No) or
        // cancel a save; the event waits until the player closes them, as before.
        const char* what = pauseMenu ? "pause menu" : phase == 5 ? "inventory" : phase == 11 ? "map" : nullptr;
        if (what == nullptr || (s_eventMenuCloseMs != 0 && now - s_eventMenuCloseMs < 1000))
            return;
        if (!b.AwaitsLocal())
        {
            static uint32_t s_pullLogged;
            if (s_pullLogged != s_pull.sinceMs)
            {
                s_pullLogged = s_pull.sinceMs;
                char code[16];
                RoomCode(s_pull.room, code);
                Log("coop: story: the together door into %s waits for this player, who is in the %s: closing it (Esc)", code, what);
            }
        }
        else if (s_eventMenuSerial != b.Serial())
        {
            s_eventMenuSerial = b.Serial();
            Log("coop: story: %s %u waits for this player, who is in the %s: closing it (Esc)", KindName(b.Current().kind), b.Current().id, what);
        }
        s_eventMenuCloseMs = now == 0 ? 1 : now;
        s_escInjectUntil = now + kSkipPressMs;
        s_escInjectEdges = 2;
        s_injectKey = kDikEscape;
        s_escInjectArmed = true;
    }

    // --- Script choices -------------------------------------------------------------------------------------
    // mes (0x31), mesSel (0x32) and mesSE (0x34) show a message. When it closes, the handler writes the
    // chosen row to thread +0x30 (0x5780B0: 1-based, 0 when there is no choice) and the script switches on
    // it: `mes ...; jmp L; ... L: RegRes rN` (tr00 T3 "Who will stay behind?" sets Flag 109 from it). One
    // PC decides (ChoiceAuthority, the host): its player answers and the answer is sent; the guest's copy
    // of the script waits at the op (nothing shown) and takes the host's answer.
    struct ChoiceOpDef
    {
        uint16_t opcode;
        uintptr_t handler;
        const char* name;
    };
    // M15: mes_common (0x33, "Use the key?" in door scripts), mes_commonSE (0x35) and mes_blend (0xD5) show a
    // message the same way (pushPhase 2, the result at +0x30 when it closes).
    constexpr ChoiceOpDef kChoiceOps[] = {{0x31, 0x5780B0, "mes"},          {0x32, 0x578320, "mesSel"},       {0x34, 0x5787B0, "mesSE"},
                                          {0x33, 0x578580, "mes_common"},   {0x35, 0x578B20, "mes_commonSE"}, {0xD5, 0x570800, "mes_blend"}};
    constexpr size_t kChoiceOpCount = sizeof(kChoiceOps) / sizeof(kChoiceOps[0]);
    constexpr unsigned kOpRegRes = 0x1B;
    constexpr uint32_t kChoiceWaitMaxMs = 120000; // then the guest shows the choice itself
    // Open items day (16 Dec 2026): the other player out of the choice's room this long (continuously) won't reach
    // it: this player answers itself then, not after the whole 120 s (M6c's design limit).
    constexpr uint32_t kChoiceAwayMs = 10000;
    OpFn s_origChoice[kChoiceOpCount];
    const uint8_t* s_choiceWaitThread;
    uint32_t s_choiceWaitSinceMs;
    uint32_t s_choicePeerAwayMs; // since when the other player is out of the waiting choice's room (0: in it)
    bool s_choiceWaiting; // for the status line

    // The message op at the thread's pc is a choice: the next op reads the result (RegRes), directly or
    // through a jmp.
    bool IsChoice(const uint8_t* t)
    {
        auto script = ThreadAt(t)->mpScript;
        int32_t pc = ThreadAt(t)->mPc;
        unsigned op = OpAt(script, pc);
        if (op >= kOpCount)
            return false;
        int32_t next = pc + 2 + ::game::script::cEventCmd::argSize(::game::script::sEventScript::sOps[op].mpSignature);
        unsigned nextOp = OpAt(script, next);
        if (nextOp == kOpRegRes)
            return true;
        if (nextOp != kOpJmp)
            return false;
        int32_t be = (static_cast<int32_t>(script[next + 2]) << 8) | script[next + 3];
        int32_t le = (static_cast<int32_t>(script[next + 3]) << 8) | script[next + 2];
        return OpAt(script, be) == kOpRegRes || OpAt(script, le) == kOpRegRes;
    }

    int ChoiceOp(size_t i, uint8_t* t)
    {
        OpFn orig = s_origChoice[i];
        uint16_t room;
        uint8_t trig;
        if (t == nullptr || !Active() || !ThreadTrigger(t, room, trig) || room == sync::kNoRoom || trig == story::kNoTrigger)
            return orig(t);
        bool choice = false;
        enhanced::Guarded([&] { choice = IsChoice(t); });
        bool replay = IsReplayThread(t);
        // M15: a spectator's copy of the other player's script shows no message: the window waits for
        // this player's key, and a spectator has nothing to answer (the host's examine text stayed
        // open on the spectating guest after the host closed it). A choice still waits for the
        // other player's answer below (nothing shown), so the copy takes the same branch.
        bool passiveCopy = replay && PassiveHere();
        if (!choice)
        {
            if (passiveCopy && ThreadAt(t)->mStep == 0)
                return SkipShown(t, room, trig, kChoiceOps[i].name, "a message");
            return orig(t);
        }
        auto& choices = s_story->Choices();
        char code[16];
        RoomCode(room, code);
        uint32_t nowMs = NowMs();
        if (s_choiceWaitThread == t)
        {
            if (s_peerRoom == room)
                s_choicePeerAwayMs = 0;
            else if (s_choicePeerAwayMs == 0)
                s_choicePeerAwayMs = nowMs;
        }
        bool peerAway = s_choiceWaitThread == t && s_choicePeerAwayMs != 0 && nowMs - s_choicePeerAwayMs > kChoiceAwayMs;
        bool waitedOut = s_choiceWaitThread == t && (nowMs - s_choiceWaitSinceMs > kChoiceWaitMaxMs || peerAway);
        if (passiveCopy && waitedOut && ThreadAt(t)->mStep == 0)
        {
            // Never shown on a spectator: no answer came (the other player's run took another branch).
            Log("coop: story: %s choice in %s T%d: no answer from the other player after %u s%s; not shown here (this player spectates), 0 taken",
                kChoiceOps[i].name, code, trig, (nowMs - s_choiceWaitSinceMs) / 1000, peerAway ? " (it is in another room)" : "");
            s_choiceWaitThread = nullptr;
            s_choiceWaiting = false;
            ThreadAt(t)->mResult = 0.0f;
            AdvanceOp(t);
            return 1;
        }
        bool automatic = false;
        if (auto rec = ::game::script::sEventScript::m_instance->getTrigInfo(room, trig))
        {
            story::TriggerClass cls = s_story->Triggers().Classify(room, trig, static_cast<uint8_t>(rec->mType), rec->mSubject);
            automatic = cls == story::TriggerClass::PlayerAuto || cls == story::TriggerClass::RoomAuto;
        }
        bool decides = choices.Decides(replay, automatic, s_story->Triggers().Owner(room)) && !passiveCopy;
        if (decides || (waitedOut && !passiveCopy) || ThreadAt(t)->mStep != 0)
        {
            s_choiceShownMs = nowMs; // the timer's message close leaves a choice alone
            if (waitedOut && ThreadAt(t)->mStep == 0)
                Log("coop: story: choice in %s T%d: no answer from the other player after %u s%s; this player answers", code, trig,
                    (nowMs - s_choiceWaitSinceMs) / 1000, peerAway ? " (it is in another room)" : "");
            int r = orig(t);
            if (r == 1)
            {
                s_choiceWaitThread = nullptr;
                s_choiceWaiting = false;
                int32_t answer = static_cast<int32_t>(ThreadAt(t)->mResult);
                if (choices.Connected() && decides)
                {
                    choices.OnLocalAnswer(room, trig, answer, s_out);
                    Flush();
                    Log("coop: story: %s choice in %s T%d answered here: %d; sent to the other player", kChoiceOps[i].name, code, trig, answer);
                }
            }
            return r;
        }
        int32_t answer = 0;
        if (choices.TakeAnswer(room, trig, NowMs(), answer))
        {
            ThreadAt(t)->mResult = static_cast<float>(answer);
            AdvanceOp(t);
            Log("coop: story: %s choice in %s T%d: the other player answered %d (waited %u ms)", kChoiceOps[i].name, code, trig, answer,
                s_choiceWaitThread == t ? NowMs() - s_choiceWaitSinceMs : 0u);
            s_choiceWaitThread = nullptr;
            s_choiceWaiting = false;
            return 1;
        }
        if (s_choiceWaitThread != t)
        {
            s_choiceWaitThread = t;
            s_choiceWaitSinceMs = NowMs();
            s_choicePeerAwayMs = s_peerRoom == room ? 0 : s_choiceWaitSinceMs;
            Log("coop: story: %s choice in %s T%d: waiting for the other player's answer", kChoiceOps[i].name, code, trig);
        }
        s_choiceWaiting = true;
        return 0;
    }

    template <size_t I>
    int __cdecl Hook_ChoiceOp(uint8_t* t)
    {
        return ChoiceOp(I, t);
    }
    template <size_t... I>
    OpFn MakeChoiceHook(size_t i, std::index_sequence<I...>)
    {
        OpFn fns[] = {&Hook_ChoiceOp<I>...};
        return fns[i];
    }

    // --- Roles ----------------------------------------------------------------------------------------------

    bool PeerSpectating()
    {
        auto& sp = s_story->Splits();
        // Also while the other player is away (spectate.h Away): its PC is passive, so the rooms it seems to be in (it
        // follows this player) have their RoomAuto triggers run here.
        return sp.RoleOf(LocalChar() == story::kBilly ? story::kRebecca : story::kBilly) == story::Role::Spectate ||
               enhanced::coop::RemotePlayerAway();
    }

    void OnRolesChanged(const char* why)
    {
        LogRoles(why);
        bool spectating = s_story->Splits().LocalSpectating();
        if (s_wasSpectating && !spectating)
            Log("coop: story: %s plays again: taking control of %s", CharName(LocalChar()), CharName(LocalChar()));
        else if (!s_wasSpectating && spectating)
            Log("coop: story: %s is out of play: spectating", CharName(LocalChar()));
        s_wasSpectating = spectating;
        s_story->Triggers().SetPassive(spectating || s_away);
        s_peerPassiveSet = PeerSpectating();
        s_story->Triggers().SetPeerPassive(s_peerPassiveSet);
    }

    // --- Session ------------------------------------------------------------------------------------------

    void DropStory(const char* why)
    {
        if (s_story == nullptr)
            return;
        story::StoryApply apply;
        sync::Outbox out;
        s_story->SetConnected(false, out, apply);
        s_story.reset();
        s_eventWatch.Clear();
        s_door = {};
        s_doorThroughMs = 0;
        s_doorFilter = false;
        s_pull.warpPending = false;
        // Review ST3: a direct playback still on finishes (the game's demo or movie phase waits for its op), without
        // this session's end barrier or the rest of the trigger. An item screen for the other player's run is the game's own.
        if (s_direct.active)
            s_direct.orphan = true;
        s_fetchWait = {};
        s_fetchRun = {};
        s_endHolds.clear();
        s_replayQueue.Clear();
        s_directWaiting.clear();
        s_choiceWaitThread = nullptr;
        s_choiceWaiting = false;
        s_tailRunners.clear();
        s_tailParamSlots.clear();
        s_objects.Clear();
        s_watchedObjects.clear();
        s_carry.active = false;
        ReleaseCarried("the session ended");
        // A valve turn in progress gives the player back (think state, held object, solid bit): the game
        // goes on without co-op, and nothing else would.
        if (s_valve.stage != ValveStage::Idle)
            enhanced::Guarded([]
            {
                auto local = LocalUnit();
                if (local != nullptr && BaseRoomOfUnit(local) == kRoomPl18 && local->mpHeld != nullptr)
                    ValveRelease(local, false);
            });
        s_valve = {};
        s_valveLastFrame = -1.0f;
        s_valveObserved = -1;
        s_valveWaitsPassed = 0;
        s_bgChangePending = false;
        s_menuCloseMs = 0;
        s_saveNoteUntil = 0;
        SetPause(false);
        Log("coop: story: off (%s)", why);
    }

    void StartStory()
    {
        story::StoryConfig c;
        c.self = Self();
        c.localCharacter = LocalChar();
        // A PC without the event's script plays it directly (RunDirect) after this grace.
        c.triggers.replayActions = false; // see RemoteTriggerResult::ActionNotReplayed
        c.barrier.directGraceMs = 1500;
        c.barrier.scriptGraceMs = 6000;
        // The other player's roles directive waits while this PC still runs that trigger (story_sync.h,
        // HoldDirective): its own run makes the same change at the op.
        c.triggerRunning = [](uint16_t room, uint8_t trigger)
        {
            auto trig = ::game::script::sEventScript::m_instance;
            return trig != nullptr && trig->running(room, trigger) != nullptr;
        };
        s_story = std::make_unique<story::StorySync>(c);
        s_story->Splits().FromFlags(GetFlag);
        s_wasSpectating = s_story->Splits().LocalSpectating();
        s_story->Triggers().SetPassive(s_wasSpectating || s_away);
        s_peerPassiveSet = PeerSpectating();
        s_story->Triggers().SetPeerPassive(s_peerPassiveSet);
        s_story->SetRoom(Self(), s_localRoom, NowMs());
        s_story->SetRoom(sync::Other(Self()), s_peerRoom, NowMs());
        s_story->SetConnected(true, s_out, s_apply);
        Flush();
        Log("coop: story: on (%s, %s)", IsHost() ? "host" : "guest", CharName(LocalChar()));
        LogRoles("from the flags");
    }

    void UpdateRooms()
    {
        s_localRoom = BaseRoomOfUnit(LocalUnit());
        // The other player's room from its latest PlayerState (fresher than the shared state's
        // PlayerRoom, which follows the room hand-off), else the shared state's.
        int peer = enhanced::coop::RemotePlayerRoom();
        if (peer < 0)
            peer = enhanced::coop::SyncPlayerRoom(false);
        s_peerRoom = peer >= 0 && peer < sync::kRoomCount ? static_cast<uint16_t>(enhanced::BaseRoom(peer)) : sync::kNoRoom;
        if (s_peerRoom >= sync::kRoomCount)
            s_peerRoom = sync::kNoRoom;
    }

    // A pull's warp: at once for an event's or a split's pull (as before), a together door's on a playable frame (not
    // under a message or a menu); one that can't start now is tried again on the next playable frames, for 15 s
    // (16 Dec 2026: the pull's single try was the only one).
    void TryPullWarp(uint32_t now, bool first)
    {
        if (!s_pull.has || !s_pull.warpPending)
            return;
        if (s_pull.room == s_localRoom)
        {
            s_pull.warpPending = false; // there already (this player's own door went the same way)
            return;
        }
        if (now - s_pull.sinceMs > 15000)
        {
            s_pull.warpPending = false;
            char code[16];
            RoomCode(s_pull.room, code);
            Log("coop: story: pull into %s dropped: no warp could start within 15 s", code);
            return;
        }
        bool door = s_pull.entry != story::kNoEntry;
        if ((door || !first) && !s_playableThisFrame)
            return;
        char code[16], what[40];
        RoomCode(s_pull.room, code);
        if (door)
            std::snprintf(what, sizeof(what), "%s:%d (door, model %d)", code, s_pull.entry, s_pull.model);
        else
            std::snprintf(what, sizeof(what), "%s (%s)", code, first ? "event or split" : "again");
        if (!enhanced::CanRequestWarp())
        {
            if (first)
                Log("coop: story: pulled into %s: warp not possible now; tried again on the next playable frames", what);
            return;
        }
        bool ok = enhanced::RequestRoomWarp(s_pull.room, door ? s_pull.entry : 0, s_pull.model, s_pull.direction);
        s_pull.warpPending = false; // a refusal (a room the warp can't take) isn't tried again
        Log("coop: story: pulled into %s: warp %s", what, ok ? "requested" : "refused");
        s_lastWarpMs = now;
    }

    // The other player's together door signals (DoorHandshake): its ready / cancel (the label "<name> is waiting for
    // you", coop.cpp), the host's go (both ready: its run goes through) and the guest's (the host takes it through).
    void ApplyDoorSignals(uint32_t now)
    {
        static const char* const kSignal[] = {"?", "ready", "cancelled", "go", "go ack"};
        for (const auto& h : s_apply.doors)
        {
            char code[16];
            RoomCode(h.m.room, code);
            unsigned sig = static_cast<unsigned>(h.m.signal);
            if (h.m.signal == story::DoorSignal::Ready)
                Log("coop: story: together door %s T%d: the other player actioned it and is ready there%s", code, h.m.trigger,
                    s_door.active && s_door.room == h.m.room && s_door.trigger == h.m.trigger ? " (this player too)" : " (\"<name> is waiting for you\" here)");
            else
                Log("coop: story: together door %s T%d: the other player's %s", code, h.m.trigger, sig < 5 ? kSignal[sig] : "?");
            if (h.step == story::DoorStep::Go)
            {
                // Host: both actioned the door. A Check door's held op goes on (its gate is open); a Start door's
                // trigger starts in UpdateDoor.
                s_story->Splits().SetDoorGo(h.m.room, h.m.trigger);
                if (s_door.active && s_door.room == h.m.room && s_door.trigger == h.m.trigger)
                    s_door.go = true;
                Log("coop: story: together door %s T%d: both players actioned it: this PC's run goes through, the other player with it", code, h.m.trigger);
            }
            else if (h.step == story::DoorStep::Through)
            {
                s_doorThroughMs = now == 0 ? 1 : now;
                if (s_door.active && s_door.room == h.m.room && s_door.trigger == h.m.trigger)
                {
                    if (s_door.gate == story::TogetherGate::Check)
                        s_door.through = true;
                    else
                        EndDoorWait("the other player's run takes this player through (the pull comes)");
                }
                Log("coop: story: together door %s T%d: both players actioned it: the other player's run takes this player through", code, h.m.trigger);
            }
        }
        Flush();
    }

    // The story's waits: this player can't do anything until the other one has done its part elsewhere, so it spectates
    // the other player (coop.h SpectateStart). dm0b T5 boosts Rebecca into the air vent (flag 204) and its CharChange2
    // hands single-player's control to her until dm02 T5's panel (the trapdoor, flag 192, split 7) gives it back to
    // Billy in dm0b. On the Billy PC the script ends at that CharChange2 (KeepOwn) with the scene off (scene_disp_off
    // before the op; its scene_disp_on comes after the door on her side): it stayed black until the rescue (session
    // feedback 16 Dec 2026, item 21). Billy now spectates Rebecca until flag 192, then is back at his place in dm0b.
    void UpdateStoryWaits()
    {
        bool wait = false;
        enhanced::Guarded([&] { wait = LocalChar() == story::kBilly && GetFlag(kFlagVentBoost) && !GetFlag(story::flags::kTrapdoor); });
        if (wait != s_billyWaits)
        {
            s_billyWaits = wait;
            if (wait)
            {
                Log("coop: story: Billy waits while Rebecca goes through the air vent (dm0b T5, flag 204; until dm02 T5's trapdoor, flag "
                    "192): spectating her");
                enhanced::coop::SpectateStart("Waiting for %s");
            }
            else
            {
                Log("coop: story: Billy's wait at the air vent is over: back to Billy");
                enhanced::coop::SpectateStop();
            }
        }
        // The scene dm0b T5 turned off before its CharChange2, in a playable frame of the wait with no event on: on again
        // (the follow's room load turns it on anyway; this is the moment before, watching her in dm0b).
        if (s_billyWaits && s_playableThisFrame && !s_story->Barrier().Active())
            enhanced::Guarded([&] {
                auto gi = ::game::game_info::sGameInfo::m_instance;
                if (gi != nullptr && (gi->mFlags & kSceneDispOff) != 0)
                {
                    gi->mFlags &= ~kSceneDispOff;
                    Log("coop: story: Billy's wait: the scene dm0b T5 turned off is shown again");
                }
            });
    }

    // Every late frame: the ready state's end (this player left the room, an event, a cancel, its script stopped),
    // the host's Start door once both are ready, the guest's hold until the host's door pulls it.
    void UpdateDoor(uint32_t now)
    {
        auto& doors = s_story->Doors();
        doors.Update(now);
        if (s_doorThroughMs != 0 && (s_pull.has || now - s_doorThroughMs > story::DoorHandshake::kGoTimeoutMs))
        {
            if (!s_pull.has)
                Log("coop: story: together door: no pull from the other player's run after %u ms: this player is free again", now - s_doorThroughMs);
            s_doorThroughMs = 0;
            doors.EndGoing();
        }
        bool cancel = s_doorCancel.exchange(false);
        if (s_door.active)
        {
            if (s_localRoom != s_door.room)
            {
                CancelDoorWait("this player left the room");
                EndDoorWait("this player left the room");
            }
            else if (s_story->Barrier().Active() || s_direct.active)
            {
                CancelDoorWait("an event");
                if (s_door.gate != story::TogetherGate::Check)
                    EndDoorWait("an event");
            }
            else if (s_door.gate == story::TogetherGate::Check && now - s_door.seenMs > 1500)
            {
                CancelDoorWait("the door's script stopped holding at its check");
                EndDoorWait("the door's script stopped holding at its check");
            }
            else if (cancel)
                CancelDoorWait(s_doorCancelWhy.load());
        }
        // Host: a Start door's trigger starts once both are ready (the exec hook lets it through: its gate is open).
        if (s_door.active && s_door.go && s_door.gate == story::TogetherGate::Start)
        {
            auto trig = ::game::script::sEventScript::m_instance;
            if (trig != nullptr && s_playableThisFrame && !s_story->Barrier().Active())
            {
                DoorWait w = s_door;
                EndDoorWait("both actioned the door: the door goes, both through together");
                Hook_EventScriptExec(trig, nullptr, w.room, w.trigger, w.type);
            }
        }
        s_doorFilter = s_door.active && !s_door.cancelled && !s_door.through && !doors.Going();
    }
    void ApplyStory(uint32_t now)
    {
        auto& a = s_apply;
        if (a.peerRestart)
            Log("coop: story: the other PC's story session started anew: its trigger, split and timer seqs start again here");
        for (const auto& h : a.heard)
        {
            static const char* const kWhy[] = {"replay", "duplicate", "this player is in another room", "ran here too (dedupe)",
                                               "disconnected", "an action: its effects come by state sync"};
            unsigned w = static_cast<unsigned>(h.result);
            if (h.result == story::RemoteTriggerResult::Replay)
                continue;
            char code[16];
            RoomCode(h.m.room, code);
            Log("coop: story: the other player's trigger %s T%d (type %d) not replayed: %s", code, h.m.index, h.m.type, w < 6 ? kWhy[w] : "?");
        }
        if (uint32_t ms = s_dropReplaysMs.exchange(0))
        {
            s_dropReplaysUntil = now + ms;
            Log("coop: story: test: the other player's trigger replays are dropped for %u ms", ms);
        }
        for (const auto& o : a.objects)
            ApplyObjectState(o, now);
        for (const auto& f : a.fetches)
            StartFetch(f, now);
        for (const auto& r : a.replays)
        {
            if (static_cast<int32_t>(s_dropReplaysUntil - now) > 0)
            {
                char code[16];
                RoomCode(r.room, code);
                Log("coop: story: test: replay of %s T%d dropped", code, r.index);
                continue;
            }
            s_replayQueue.Push(r, now);
        }
        // Replays run on a playable frame in their room (one that arrives during the door or room
        // load into it waits for its end, however long the door takes on this PC), straight
        // through 0x57F800: the authority already accepted them.
        auto trig = ::game::script::sEventScript::m_instance;
        std::vector<story::ReadyReplay> ready;
        std::vector<story::DroppedReplay> dropped;
        s_replayQueue.Update(s_localRoom, trig != nullptr && s_playableThisFrame, now, ready, dropped);
        for (const auto& d : dropped)
        {
            char code[16];
            RoomCode(d.m.room, code);
            Log("coop: story: replay of %s T%d dropped after %u ms (%s)", code, d.m.index, d.waitedMs,
                d.why == story::ReplayDrop::Away ? "this player is in another room" : "the room never became playable here");
        }
        // The peer's run stays recent here while its replay waits or its replayed script runs: this
        // PC's own scanner doesn't start the trigger as a run of its own meanwhile, nor right after.
        s_replayQueue.ForEach([&](const story::TriggerFired& r) { s_story->Triggers().KeepReplay(r.room, r.index, now); });
        // Any room phase but Main (a cutscene, a script's event, a menu, a message, a door): the room's triggers
        // aren't scanned, so the dedupe window holds still (HoldWindow).
        if (auto rc = ::game::room::sRoomControl::m_instance)
        {
            int phase = rc->mPhases.mPhase;
            if (phase >= 0 && phase != kPhaseMain)
                s_story->Triggers().HoldWindow(now);
        }
        // Every running trigger's record stays recent while it runs (KeepRunning).
        if (trig != nullptr)
        {
            auto threads = reinterpret_cast<uint8_t*>(trig) + 0x114;
            for (int k = 0; k < 8; k++)
            {
                uint8_t* t = threads + k * 0x88;
                uint16_t room;
                uint8_t index;
                if (t[0] != 0 && ThreadTrigger(t, room, index) && room != sync::kNoRoom && index != story::kNoTrigger)
                    s_story->Triggers().KeepRunning(room, index, now);
            }
        }
        for (size_t i = 0; i < s_replayThreads.size();)
        {
            ReplayThread r = s_replayThreads[i];
            if (!IsReplayThread(r.thread))
                continue; // ended or reused: IsReplayThread erased it
            s_story->Triggers().KeepReplay(r.room, r.index, now);
            i++;
        }
        for (const auto& q : ready)
        {
            const story::TriggerFired& r = q.m;
            char code[16];
            RoomCode(r.room, code);
            if (trig->running(r.room, r.index) == nullptr)
            {
                uint32_t res = trig->exec(r.room, r.index, r.type);
                ResetOrdinal(res);
                auto rt = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(res));
                NoteReplayThread(rt, r.room, r.index);
                if (rt != nullptr && r.cls == story::TriggerClass::PlayerAuto)
                {
                    ForgetSwapped(rt);
                    NoteTailRunner(rt, r.room, r.index, PeerChar(), false);
                }
                s_story->Triggers().KeepReplay(r.room, r.index, now);
                static const char* const kClass[] = {"Local", "Action", "PlayerAuto", "RoomAuto"};
                if (q.waitedMs > 50)
                    Log("coop: story: trigger %s T%d (type %d, %s) replayed from the other player (%s, after the room load: waited %u ms)", code,
                        r.index, r.type, kClass[static_cast<int>(r.cls) & 3], res != 0 ? "started" : "not started", q.waitedMs);
                else
                    Log("coop: story: trigger %s T%d (type %d, %s) replayed from the other player (%s)", code, r.index, r.type,
                        kClass[static_cast<int>(r.cls) & 3], res != 0 ? "started" : "not started");
                s_deferSyncInbox = true;
            }
            else
                Log("coop: story: replay of %s T%d not started: the trigger is already running here", code, r.index);
        }
        for (const auto& p : a.pulls)
        {
            char code[16];
            RoomCode(p.room, code);
            const char* why = p.reason == story::PullReason::Event ? "event" : p.entry != story::kNoEntry ? "door" : "split";
            if (p.room == s_localRoom)
            {
                Log("coop: story: pull to %s (%s): already here", code, why);
                continue;
            }
            // Both players pressed a together door at once, or a split's SubMove and the door after it: one warp.
            if (s_pull.has && s_pull.room == p.room && now - s_pull.sinceMs < 15000)
            {
                Log("coop: story: pull to %s (%s): already on the way", code, why);
                continue;
            }
            if (s_door.active)
            {
                CancelDoorWait("pulled into another room");
                EndDoorWait("pulled into another room");
            }
            s_pull = {};
            s_pull.has = true;
            s_pull.room = p.room;
            s_pull.entry = p.entry;
            if (const story::TogetherDoor* d = p.entry != story::kNoEntry ? story::FindTogetherDoorTo(p.room, p.entry) : nullptr)
            {
                s_pull.model = d->model;
                s_pull.direction = d->direction;
            }
            std::memcpy(s_pull.pos, p.pos, sizeof(s_pull.pos));
            s_pull.yaw = p.yaw;
            s_pull.sinceMs = now;
            s_pull.warpPending = true;
            TryPullWarp(now, true);
        }
        TryPullWarp(now, false);
        ApplyDoorSignals(now);
        UpdateDoor(now);
        // A direct playback starts on a playable frame (the barrier releases this PC only once it
        // was playable in the room; this covers a load that began after the release).
        for (const auto& e : a.playDirect)
            s_directWaiting.push_back(e);
        if (s_playableThisFrame && !s_directWaiting.empty())
        {
            for (const auto& e : s_directWaiting)
            {
                // Still this event's playback (not cancelled or ended while this PC loaded).
                const auto& b = s_story->Barrier();
                if (b.Stage() == story::BarrierStage::Playing && b.Current().serial == e.serial)
                    StartDirect(e, now);
                else
                    Log("coop: story: direct %s %u not played: event %u is over", KindName(e.kind), e.id, e.serial);
            }
            s_directWaiting.clear();
        }
        for (const auto& r : a.releases)
        {
            static const char* const kPhase[] = {"?", "start", "end", "skip", "cancel"};
            unsigned ph = static_cast<unsigned>(r.phase);
            Log("coop: story: event %u release: %s%s", r.serial, ph < 5 ? kPhase[ph] : "?", r.timedOut ? " (timed out)" : "");
            if (r.phase == story::ReleasePhase::Skip)
            {
                // The vote passed: Esc on this PC too (the game's own skip of the demo / movie).
                s_escFilter = false;
                s_escInjectUntil = now + kSkipPressMs;
                s_escInjectEdges = 2;
                s_injectKey = kDikEscape;
                s_escInjectArmed = true;
                // Again once a second while the event still plays here, for 30 s: at ~5 fps (second PC acceptance,
                // 16 Dec 2026) Demo 26's fade-in ignored Esc for ~10 s, longer than the 8 presses there were.
                s_skipPressesLeft = 30;
                s_nextSkipPressMs = now + 1000;
                Log("coop: story: event %u skipped by vote; pressing Esc here", r.serial);
            }
        }
        for (const auto& v : a.peerVotes)
            Log("coop: story: the other player %s skipping event %u", v.skip ? "votes for" : "withdraws from", v.serial);
        for (const auto& d : a.heldDirectives)
        {
            char code[16];
            RoomCode(d.room, code);
            Log("coop: story: the other player's roles directive (split op %u in %s T%d) waits: this PC's run of that trigger isn't there yet",
                static_cast<unsigned>(d.op), code, d.trigger);
        }
        if (!a.directives.empty())
            OnRolesChanged("the other player's directive");
        // Spectating: go through the other player's door with it, as it starts (its PlayerState says so,
        // kStateDoor), with the same door (model, direction, entry) and this PC's door skip. Waiting for its
        // room to change and stay (below) started this transition 1.7-2.2 s after the other PC's, the whole
        // door with door skip on (Ted/Emily 15 Dec 2026; 16 Dec 2026 fix).
        enhanced::coop::RemoteDoorInfo door;
        bool follows = s_story->Splits().LocalSpectating() || s_awayFollow; // a split's spectator, or a player away
        bool remoteDoor = follows && enhanced::coop::RemoteDoor(door);
        if (!remoteDoor)
            s_doorFollowed = false;
        else if (!s_doorFollowed && s_playableThisFrame && !s_story->Barrier().Active() && enhanced::CanRequestWarp())
        {
            auto local = LocalUnit();
            s_doorFollowed = true;
            if (local != nullptr && door.fromRoom == BaseRoomOfUnit(local) && door.room != door.fromRoom)
            {
                char code[16];
                RoomCode(door.room, code);
                bool ok = enhanced::RequestRoomWarp(door.room, door.entry, door.model, door.direction);
                Log("coop: story: spectating: the other player's door to %s:%d started; through it here too (model %d, %s)", code,
                    door.entry, door.model, ok ? "door requested" : "refused");
                if (ok)
                    s_lastWarpMs = now;
            }
        }
        // Spectating: follow the other player once its room has been stable for a moment (a door it
        // just went through may still be loading there) and no event is on (events pull).
        uint16_t followRoom = a.spectatorWarp;
        if (followRoom == sync::kNoRoom && s_awayFollow && s_peerRoom != sync::kNoRoom && s_peerRoom != s_localRoom)
            followRoom = s_peerRoom; // away (spectate.h Away): as a split's spectator follows
        if (followRoom != s_followRoom)
        {
            s_followRoom = followRoom;
            s_followSinceMs = now;
        }
        if (s_followRoom != sync::kNoRoom && now - s_followSinceMs >= 1000 && now - s_lastWarpMs >= 3000 && s_playableThisFrame &&
            !s_story->Barrier().Active() && enhanced::CanRequestWarp())
        {
            char code[16];
            RoomCode(s_followRoom, code);
            bool ok = enhanced::RequestRoomWarp(s_followRoom, 0);
            Log("coop: story: spectating: following the other player into %s (%s)", code, ok ? "warp requested" : "warp refused");
            s_lastWarpMs = now;
        }
        // The other player's away state comes with its PlayerState: the triggers' side for it follows.
        if (bool peerPassive = PeerSpectating(); peerPassive != s_peerPassiveSet)
        {
            s_peerPassiveSet = peerPassive;
            s_story->Triggers().SetPeerPassive(peerPassive);
            Log("coop: story: the other player %s: %s", peerPassive ? "spectates (away)" : "plays again",
                peerPassive ? "the RoomAuto triggers of the rooms it shares with this player run here" : "the room owner runs them");
        }
        UpdateStoryWaits();
        a.Clear();
    }

    // Esc during a synced event this PC plays: this player's skip vote (the hooks keep the game
    // from seeing it). The host's barrier releases the skip once both voted, or the host's vote
    // alone after skipTimeoutMs.
    void UpdateSkipVote(uint32_t now)
    {
        auto& b = s_story->Barrier();
        bool filter = b.LocalPlays() && !b.Skipped();
        // A spectator outside an event gets its Esc (and the pad's Start) like a player: the pause menu
        // (sGamePause) opens on it. M6d held it back (M6b's black screen in ch03, SubMenuMode 13); the keys that
        // need a character (the inventory, the map) are held back from the players' logic instead (coop.cpp,
        // Hook_PlayerLogicPad).
        bool pressed = s_escVote.exchange(false);
        // Skipped, but still playing here a second later: the press came too early; press again.
        if (!b.LocalPlays() || !b.Skipped())
            s_skipPressesLeft = 0;
        else if (s_skipPressesLeft > 0 && static_cast<int32_t>(now - s_nextSkipPressMs) >= 0)
        {
            s_skipPressesLeft--;
            s_nextSkipPressMs = now + 1000;
            s_escInjectUntil = now + kSkipPressMs;
            s_escInjectEdges = 2;
            s_injectKey = kDikEscape;
            s_escInjectArmed = true;
            Log("coop: story: event %u still playing here after the skip; pressing Esc again", b.Serial());
        }
        if (filter && pressed && !b.Voted(Self()))
        {
            b.VoteSkip(true, now, s_out);
            Log("coop: story: Esc: skip vote for event %u (%s %u)%s", b.Serial(), KindName(b.Current().kind), b.Current().id,
                !b.Watches(sync::Other(Self()))  ? "; the other player doesn't watch it: skips now"
                : b.Voted(sync::Other(Self())) ? "; the other player voted too"
                : IsHost()                     ? "; passes alone in 5 s"
                                               : "; the host decides");
        }
        s_escFilter = filter;
    }

    void UpdateStatus()
    {
        s_status[0] = '\0';
        if (s_story == nullptr)
            return;
        auto& b = s_story->Barrier();
        if (s_story->Splits().LocalSpectating())
        {
            if (s_story->Splits().EndsAt(LocalChar()) == story::SplitId::TrainPartner)
                std::snprintf(s_status, sizeof(s_status), "spectating until %s joins", CharName(LocalChar()));
            else
                std::snprintf(s_status, sizeof(s_status), "spectating");
        }
        switch (b.Stage())
        {
        case story::BarrierStage::WaitStart:
            std::snprintf(s_status + std::strlen(s_status), sizeof(s_status) - std::strlen(s_status), "%sholding for %s %u", s_status[0] ? ", " : "",
                          KindName(b.Current().kind), b.Current().id);
            break;
        case story::BarrierStage::Playing:
        {
            const char* vote = "";
            if (!b.Skipped() && b.LocalPlays() && !b.Watches(sync::Other(Self())))
                vote = b.Voted(Self()) ? ", skipping" : ", Esc: skip";
            else if (!b.Skipped() && b.Voted(Self()))
                vote = ", skip voted";
            else if (!b.Skipped() && b.Voted(sync::Other(Self())))
                vote = ", Esc: skip too";
            std::snprintf(s_status + std::strlen(s_status), sizeof(s_status) - std::strlen(s_status), "%s%s %u%s", s_status[0] ? ", " : "",
                          KindName(b.Current().kind), b.Current().id, vote);
            break;
        }
        case story::BarrierStage::WaitEnd:
            // Sat out (another room) or released without this PC: it plays on; only the other one watches.
            if (b.ShouldHold())
                std::snprintf(s_status + std::strlen(s_status), sizeof(s_status) - std::strlen(s_status), "%swaiting for the other player",
                              s_status[0] ? ", " : "");
            else
                std::snprintf(s_status + std::strlen(s_status), sizeof(s_status) - std::strlen(s_status), "%sthe other player watches %s %u",
                              s_status[0] ? ", " : "", KindName(b.Current().kind), b.Current().id);
            break;
        default:
            break;
        }
        if (s_choiceWaiting)
            std::snprintf(s_status + std::strlen(s_status), sizeof(s_status) - std::strlen(s_status), "%sthe other player chooses", s_status[0] ? ", " : "");
        char hint[40];
        if (b.Stage() == story::BarrierStage::Idle && ValveHint(hint, sizeof(hint)))
            std::snprintf(s_status + std::strlen(s_status), sizeof(s_status) - std::strlen(s_status), "%s%s", s_status[0] ? ", " : "", hint);
        if (s_saveNoteUntil != 0)
        {
            if (static_cast<int32_t>(NowMs() - s_saveNoteUntil) < 0)
                std::snprintf(s_status + std::strlen(s_status), sizeof(s_status) - std::strlen(s_status), "%s%s", s_status[0] ? ", " : "", s_saveNote);
            else
                s_saveNoteUntil = 0;
        }
        s_choiceWaiting = false;
    }
}

namespace enhanced::coop
{
    void InstallStoryHooks()
    {
        if (!Opt().story || !Opt().sync)
            return;
        int n = 0;
        for (auto site : kEventScriptExecSites)
        {
            auto p = reinterpret_cast<const uint8_t*>(site);
            int32_t rel;
            std::memcpy(&rel, p + 1, sizeof(rel));
            if (p[0] != 0xE8 || site + 5 + rel != kEventScriptExec)
            {
                Log("coop: story: unexpected code at 0x%08X; not patched", static_cast<unsigned>(site));
                continue;
            }
            uint8_t code[5] = {0xE8};
            int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_EventScriptExec) - (site + 5));
            std::memcpy(code + 1, &newRel, sizeof(newRel));
            n += WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code)) ? 1 : 0;
        }
        auto slot = [](int op) { return reinterpret_cast<void**>(&::game::script::sEventScript::sOps[op].mpHandler); };
        auto hookOp = [&](int op, uintptr_t expected, void* hook, OpFn& orig) {
            if (reinterpret_cast<uintptr_t>(*slot(op)) != expected)
            {
                Log("coop: story: op 0x%03X handler is 0x%08X, not 0x%08X; not hooked", op, static_cast<unsigned>(reinterpret_cast<uintptr_t>(*slot(op))),
                    static_cast<unsigned>(expected));
                return 0;
            }
            orig = reinterpret_cast<OpFn>(*slot(op));
            return WriteMemory(slot(op), &hook, sizeof(hook)) ? 1 : 0;
        };
        int e = hookOp(0xE3, 0x571890, reinterpret_cast<void*>(&Hook_DemoStart), s_origDemo);
        e += hookOp(0xB7, 0x56E180, reinterpret_cast<void*>(&Hook_PlayMovie), s_origMovie);
        int s = 0;
        for (size_t i = 0; i < kSplitOpCount; i++)
        {
            void* current = *slot(kSplitOps[i].opcode);
            void* hook = reinterpret_cast<void*>(MakeSplitHook(i, std::make_index_sequence<kSplitOpCount>{}));
            s_origSplit[i] = reinterpret_cast<OpFn>(current);
            s += WriteMemory(slot(kSplitOps[i].opcode), &hook, sizeof(hook)) ? 1 : 0;
        }
        int pc = hookOp(0x81, 0x569C30, reinterpret_cast<void*>(&Hook_PlayerCheck), s_origPlayerCheck);
        int ep = hookOp(0x92, 0x56ACE0, reinterpret_cast<void*>(&Hook_EventProc), s_origEventProc);
        ep += hookOp(0x93, 0x56AD80, reinterpret_cast<void*>(&Hook_EventProcWait), s_origEventProcWait);
        ep += hookOp(0xA6, 0x56CD10, reinterpret_cast<void*>(&Hook_EventPhaseOut), s_origEventPhaseOut);
        int sv = hookOp(kOpSavePoint, 0x57A9D0, reinterpret_cast<void*>(&Hook_SavePoint), s_origSavePoint);
        int vp = 0;
        {
            auto p = reinterpret_cast<const uint8_t*>(kValveGetSubCall);
            int32_t rel;
            std::memcpy(&rel, p + 1, sizeof(rel));
            if (p[0] == 0xE8 && kValveGetSubCall + 5 + rel == kGetSub)
            {
                uint8_t code[5] = {0xE8};
                int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_ValvePartner) - (kValveGetSubCall + 5));
                std::memcpy(code + 1, &newRel, sizeof(newRel));
                vp = WriteMemory(reinterpret_cast<void*>(kValveGetSubCall), code, sizeof(code)) ? 1 : 0;
            }
            else
                Log("coop: story: unexpected code at 0x%08X; EventProc 24 keeps the partner", static_cast<unsigned>(kValveGetSubCall));
        }
        pc += hookOp(kOpParamFlagMB, 0x577220, reinterpret_cast<void*>(&Hook_ParamFlagMB), s_origParamFlagMB);
        pc += hookOp(::game::script::cEventCmd::kOpInRoomCheck, ::game::script::cEventCmd::kInRoomCheck, reinterpret_cast<void*>(&Hook_InRoomCheck),
                     s_origInRoomCheck);
        int it = 0;
        for (size_t i = 0; i < kItemOpCount; i++)
        {
            void* current = *slot(kItemOps[i].opcode);
            void* hook = reinterpret_cast<void*>(MakeItemHook(i, std::make_index_sequence<kItemOpCount>{}));
            s_origItem[i] = reinterpret_cast<OpFn>(current);
            it += WriteMemory(slot(kItemOps[i].opcode), &hook, sizeof(hook)) ? 1 : 0;
        }
        int so = 0;
        for (size_t i = 0; i < kSubjectOpCount; i++)
        {
            void* hook = reinterpret_cast<void*>(MakeSubjectHook(i, std::make_index_sequence<kSubjectOpCount>{}));
            so += hookOp(kSubjectOps[i].opcode, kSubjectOps[i].handler, hook, s_origSubject[i]);
        }
        int ob = 0;
        for (size_t i = 0; i < kObjectOpCount; i++)
        {
            void* hook = reinterpret_cast<void*>(MakeObjectHook(i, std::make_index_sequence<kObjectOpCount>{}));
            ob += hookOp(kObjectOps[i].opcode, kObjectOps[i].handler, hook, s_origObject[i]);
        }
        Log("coop: story: room object ops hooked %d/%zu (the other player's action moves this PC's objects too)", ob, kObjectOpCount);
        int ch = 0;
        for (size_t i = 0; i < kChoiceOpCount; i++)
        {
            void* hook = reinterpret_cast<void*>(MakeChoiceHook(i, std::make_index_sequence<kChoiceOpCount>{}));
            ch += hookOp(kChoiceOps[i].opcode, kChoiceOps[i].handler, hook, s_origChoice[i]);
        }
        int m15 = 0;
        for (size_t i = 0; i < kDoorOpCount; i++)
        {
            void* hook = reinterpret_cast<void*>(MakeDoorHook(i, std::make_index_sequence<kDoorOpCount>{}));
            m15 += hookOp(kDoorOps[i].opcode, kDoorOps[i].handler, hook, s_origDoor[i]);
        }
        for (size_t i = 0; i < kResultOpCount; i++)
        {
            void* hook = reinterpret_cast<void*>(MakeResultHook(i, std::make_index_sequence<kResultOpCount>{}));
            m15 += hookOp(kResultOps[i].opcode, kResultOps[i].handler, hook, s_origResult[i]);
        }
        m15 += hookOp(::game::script::cEventCmd::kOpSub, ::game::script::cEventCmd::kSub, reinterpret_cast<void*>(&Hook_Sub), s_origSub);
        m15 += hookOp(::game::script::cEventCmd::kOpSubReadyGet, ::game::script::cEventCmd::kSubReadyGet, reinterpret_cast<void*>(&Hook_SubReadyGet),
                      s_origSubReadyGet);
        int tc = 0;
        auto hookCond = [&](int type, uintptr_t expected, void* hook, CondFn& orig) {
            auto entry = reinterpret_cast<void**>(&::game::script::sEventScript::sConditions[type]);
            if (reinterpret_cast<uintptr_t>(*entry) != expected)
            {
                Log("coop: story: condition %d is 0x%08X, not 0x%08X; not hooked", type, static_cast<unsigned>(reinterpret_cast<uintptr_t>(*entry)),
                    static_cast<unsigned>(expected));
                return 0;
            }
            orig = reinterpret_cast<CondFn>(*entry);
            return WriteMemory(entry, &hook, sizeof(hook)) ? 1 : 0;
        };
        int zc = hookCond(4, kTrigOnSurf, reinterpret_cast<void*>(&Hook_TrigOnSurf), s_origCondIn);
        zc += hookCond(5, kTrigNotOnSurf, reinterpret_cast<void*>(&Hook_TrigNotOnSurf), s_origCondOut);
        {
            auto entry = reinterpret_cast<void**>(&::game::script::sEventScript::sConditions[kCondTimer]);
            if (reinterpret_cast<uintptr_t>(*entry) == kTrigTimeOut)
            {
                s_origTimerCond = reinterpret_cast<CondFn>(*entry);
                void* hook = reinterpret_cast<void*>(&Hook_TrigTimeOut);
                tc = WriteMemory(entry, &hook, sizeof(hook)) ? 1 : 0;
            }
            else
                Log("coop: story: condition 18 is 0x%08X, not 0x%08X; not hooked", static_cast<unsigned>(reinterpret_cast<uintptr_t>(*entry)),
                    static_cast<unsigned>(kTrigTimeOut));
        }
        Log("coop: story: trigger start call sites hooked %d/3, event ops %d/2, split ops %d/%zu, item ops %d/%zu, PlayerCheck + ParamFlagMB + InRoomCheck %d/3, choice ops %d/%zu, "
            "character ops %d/%zu, timer condition %d, zone conditions %d/2, EventProc, EventProcWait, EventPhaseOut %d/3, save_point %d, valve turner %d, "
            "door + result + Sub + Sub_ReadyGet ops %d/%zu",
            n, e, s, kSplitOpCount, it, kItemOpCount, pc, ch, kChoiceOpCount, so, kSubjectOpCount, tc, zc, ep, sv, vp, m15, kDoorOpCount + kResultOpCount + 2);
    }

    bool StoryQueueMessage(uint16_t type, const std::vector<uint8_t>& payload)
    {
        if (!story::IsStoryMessage(type))
            return false;
        if (!Opt().story)
            return true;
        if (type == static_cast<uint16_t>(story::StoryMessage::RunsInProgress))
        {
            // Not through the inbox: it comes ahead of a record, while this PC's story session is off (and the
            // inbox is cleared when a new connection's first frame drops the old session).
            story::RunsInProgress m;
            if (IsHost() || !story::Decode(payload, m))
                return true;
            s_reloaded.Set(m, NowMs());
            char list[256] = "";
            size_t n = 0;
            for (const auto& r : m.runs)
            {
                char code[16];
                RoomCode(r.room, code);
                if (n + 40 < sizeof(list))
                    n += static_cast<size_t>(std::snprintf(list + n, sizeof(list) - n, "%s%s T%u (%u events, at 0x%X)", n > 0 ? ", " : "", code, r.trigger,
                                                           r.events, r.pc));
            }
            Log("coop: story: the host's trigger runs in progress for the record that follows: %s", n > 0 ? list : "none");
            return true;
        }
        QueueBounded(s_inbox, type, true, payload, "story");
        return true;
    }

    void StorySendRunsInProgress()
    {
        if (!Opt().story || !Opt().sync || !GetConfig().session || !IsHost())
            return;
        story::RunsInProgress m;
        char list[256] = "";
        size_t n = 0;
        Guarded([&]
        {
            auto trig = ::game::script::sEventScript::m_instance;
            if (trig == nullptr)
                return;
            for (int i = 0; i < ::game::script::sEventScript::kThreadCount && m.runs.size() < story::kMaxRunsInProgress; i++)
            {
                auto t = reinterpret_cast<uint8_t*>(&trig->mThreads[i]);
                uint16_t room = sync::kNoRoom;
                uint8_t index = story::kNoTrigger;
                auto o = OrdinalOf(t);
                if (ThreadAt(t)->mActive == 0 || ThreadAt(t)->mpScript == nullptr || o == nullptr || o->count == 0 ||
                    !ThreadTrigger(t, room, index) || room == sync::kNoRoom || index == story::kNoTrigger)
                    continue;
                story::RunInProgress run;
                run.room = room;
                run.trigger = index;
                run.events = o->count;
                run.pc = ThreadAt(t)->mCallDepth == 0 && ThreadAt(t)->mPc >= 0 ? static_cast<uint32_t>(ThreadAt(t)->mPc) : story::kNoPc;
                run.lastEventPc = o->lastPc >= 0 ? static_cast<uint32_t>(o->lastPc) : story::kNoPc;
                m.runs.push_back(run);
                char code[16];
                RoomCode(room, code);
                if (n + 40 < sizeof(list))
                    n += static_cast<size_t>(std::snprintf(list + n, sizeof(list) - n, "%s%s T%u (%u events, at 0x%X)", n > 0 ? ", " : "", code, index,
                                                           o->count, ThreadAt(t)->mPc));
            }
        });
        auto bytes = story::Encode(m);
        if (!net::SendReliable(static_cast<uint16_t>(story::StoryMessage::RunsInProgress), bytes.data(), bytes.size()))
            Log("coop: story: RunsInProgress not sent");
        else
            Log("coop: story: trigger runs in progress sent ahead of the record: %s", n > 0 ? list : "none");
    }

    // A flag from the other player that swaps a room's variant live (story::kLiveBgChangeFlags: every
    // writer runs CheckBgChange). With both players in one room a replay or rest of the writer's run swaps
    // the room itself, and PumpBgChange runs CheckBgChange after it (an Action has neither); with this player elsewhere (tr11 T3's power reached Billy in tr22, whose door
    // kept the unpowered script until he left and came back, 16 Dec 2026) CheckBgChange runs here, as it
    // does in single-player for the partner's room.
    void RunDebugTrigger();
    void StoryRemoteBgChangeFlag(uint16_t flag)
    {
        if (!Active() || !story::LiveBgChangeFlag(flag))
            return;
        auto& ta = s_story->Triggers();
        auto local = LocalUnit();
        if (local == nullptr)
            return;
        uint16_t self = ta.RoomOf(ta.Self()), other = ta.RoomOf(sync::Other(ta.Self()));
        char code[16];
        RoomCode(BaseRoomOfUnit(local), code);
        if (!s_bgChangePending)
            s_bgChangeSinceMs = NowMs();
        s_bgChangePending = true;
        s_bgChangeRoom = BaseRoomOfUnit(local);
        // In the same room the writer's replay or tail swaps it, if there is one; an Action trigger has neither (pl0d
        // T6's lift: the presser went to pl1b, the other player stayed in pl0d, 16 Dec 2026). PumpBgChange waits for
        // a replay or tail of the other player's run to end and then runs CheckBgChange (a no-op if it swapped).
        if (self == other && self != sync::kNoRoom)
            Log("coop: story: flag %u from the other player selects another variant in this room (%s): CheckBgChange here once no replay or rest of its run "
                "runs (pumped)",
                flag, code);
        else
            Log("coop: story: flag %u from the other player (in another room) selects another variant: CheckBgChange here (%s, pumped)", flag, code);
    }

    void StoryOnPlayable()
    {
        s_playableThisFrame = true;
        if (!Active())
        {
            if (ValveAlone())
                ValveOnPlayable(NowMs());
            return;
        }
        PumpBgChange(NowMs());
        RunDebugTrigger();
        ValveOnPlayable(NowMs());
        // A pull: put the player where the event wants it once the room is ours.
        if (s_pull.has)
        {
            uint32_t now = NowMs();
            auto local = LocalUnit();
            if (local != nullptr && BaseRoomOfUnit(local) == s_pull.room)
            {
                char code[16];
                RoomCode(s_pull.room, code);
                if (s_pull.entry != story::kNoEntry)
                    Log("coop: story: pulled player in %s through the door (entry %d)", code, s_pull.entry);
                else
                {
                    local->mPos[0] = s_pull.pos[0];
                    local->mPos[1] = s_pull.pos[1];
                    local->mPos[2] = s_pull.pos[2];
                    local->setAngle(s_pull.yaw);
                    Log("coop: story: pulled player placed in %s at (%.0f, %.0f, %.0f)", code, s_pull.pos[0], s_pull.pos[1], s_pull.pos[2]);
                }
                s_pull.has = false;
            }
            else if (now - s_pull.sinceMs > 15000)
                s_pull.has = false;
        }
    }

    void StoryOnLateFrame()
    {
        if (!Opt().story || !Opt().sync)
            return;
        Guarded([&]
        {
            bool connected = net::GetState() == net::State::Connected;
            if (!connected)
                s_reloaded.Clear();
            if (!connected || s_connection != net::ConnectionCount())
            {
                DropStory(connected ? "new connection" : "disconnected");
                s_connection = connected ? net::ConnectionCount() : 0;
                s_inbox.Clear();
            }
            bool syncActive = SyncActive();
            if (!syncActive && s_syncWasActive)
                DropStory("the shared state is resyncing");
            s_syncWasActive = syncActive;
            UpdateRooms();
            if (syncActive && s_story == nullptr && connected && s_localRoom != sync::kNoRoom)
                StartStory();
            if (s_story != nullptr)
            {
                uint32_t now = NowMs();
                s_story->SetRoom(Self(), s_localRoom, now);
                s_story->SetRoom(sync::Other(Self()), s_peerRoom, now);
                s_story->SetLocalPlayable(s_playableThisFrame, now);
                // The received messages, in order; after a replay the rest waits a frame (the
                // replayed script must start first).
                net::Message m;
                while (s_apply.replays.empty() && s_inbox.Pop(1, m))
                {
                    s_story->OnMessage(m.type, m.payload.data(), m.payload.size(), now, s_out, s_apply);
                }
                s_story->Update(now, s_out, s_apply);
                WatchEventThread(now);
                UpdateTimer(now);
                ApplyStory(now);
                WatchObjects(now);
                WatchPush(now);
                ResendRoomCrates(now);
                std::vector<story::ObjectState> sentObjects;
                s_objects.Update(now, s_out, &sentObjects);
                for (const auto& o : sentObjects)
                    NoteObjectRun(s_objectsSent, o, now);
                EndObjectRuns(now);
        // A ride the rest of the other player's run started and never ended (its thread stopped, a room change).
        if (s_tailRide)
        {
            auto local = LocalUnit();
            if (local == nullptr || local->mpParent == nullptr)
            {
                s_tailRide = false;
                if (local != nullptr && local->mpScene != nullptr)
                    RunScriptOp(local->mpScene->mBaseRoom, {0x00, static_cast<uint8_t>(kOpPlayerContinue)});
                Log("coop: story: this player is off its room object without the script's detach: unpaused");
            }
        }
        if (s_carried.active)
        {
            auto local = LocalUnit();
            int scriptRoom = local != nullptr && local->mpScene != nullptr ? local->mpScene->mBaseRoom : -1;
            if (scriptRoom != s_carried.threadRoom)
                ReleaseCarried("this player left the room");
            else if (now - s_carriedMs > kCarryTimeoutMs)
                ReleaseCarried("no state from the other player's run");
        }
                UpdateSkipVote(now);
                UpdateEventMenuClose(now);
                Flush();
                // Keep the player still while an event waits to start or for the other PC to end.
                SetPause(s_story->Barrier().ShouldHold());
            }
            else
            {
                // M14: a followed new game's opening (no story session yet): Esc is a skip vote there.
                // M19: the start caption of a followed new game or load owns it (its own skip vote).
                bool caption = enhanced::coop::SyncCaptionOwnsEsc();
                bool opening = !caption && enhanced::coop::SyncInOpening();
                bool pressed = s_escVote.exchange(false);
                if (caption && pressed)
                    enhanced::coop::SyncCaptionEsc();
                else if (opening && pressed)
                    enhanced::coop::SyncOpeningEsc(NowMs());
                s_escFilter = opening || caption;
            }
            RunDirect(NowMs());
            RunFetch(NowMs());
            UpdateStatus();
        });
        s_playableThisFrame = false;
    }

    const char* StoryStatus() { return s_status; }

    void StoryDebugFill(int& on, int& spectating, int& stage, int& kind, int& id)
    {
        on = s_story != nullptr ? 1 : 0;
        spectating = stage = kind = id = 0;
        if (s_story == nullptr)
            return;
        spectating = s_story->Splits().LocalSpectating() ? 1 : 0;
        auto& b = s_story->Barrier();
        stage = static_cast<int>(b.Stage());
        if (b.Stage() != story::BarrierStage::Idle)
        {
            kind = static_cast<int>(b.Current().kind);
            id = static_cast<int>(b.Current().id);
        }
    }

    void StoryPressKey(bool enter, const char* why)
    {
        uint32_t now = NowMs();
        s_escInjectUntil = now + kSkipPressMs;
        s_escInjectEdges = 2;
        s_injectKey = enter ? kDikReturn : kDikEscape;
        s_escInjectArmed = true;
        Log("coop: story: %s; pressing %s here", why, enter ? "Enter" : "Esc");
    }
    void StoryPressEsc(const char* why) { StoryPressKey(false, why); }

    // Tests (bot CoopTest 43): any key through the same injection, the keyboard state and the buffered data both. The
    // inventory's command lists and the combine pick read the buffered data, which the bot's own key input (the state
    // only) doesn't reach.
    void StoryTestPressKey(uint8_t dik)
    {
        uint32_t now = NowMs();
        s_escInjectUntil = now + kSkipPressMs;
        s_escInjectEdges = 2;
        s_injectKey = dik;
        s_escInjectArmed = true;
        Log("coop: story: bot key 0x%02X (CoopTest 43): pressing it here", dik);
    }

    void StoryHealth(char* out, size_t size)
    {
        std::snprintf(out, size, "story inbox %zu (overflows %u) replays %zu holds %zu threads %zu/%zu/%zu/%zu suppress %zu",
                      s_inbox.Count(), static_cast<unsigned>(s_inbox.Stats().overflows), s_replayQueue.Size(),
                      s_endHolds.size(), s_replayThreads.size(), s_tailParamSlots.size(), s_swappedThreads.size(),
                      s_tailRunners.size(), s_suppressLogs.size());
    }

    void StoryTestDropReplays(uint32_t ms) { s_dropReplaysMs = ms == 0 ? 1 : ms; }

    // Test (bot CoopTest 19, open items day): trigger `index` of this player's room starts on the next playable frame as if
    // its condition had fired here (an examine or item use without the facing, the key and the item screen), through the
    // co-op trigger hook, so the authority decides and sends it as for a real press.
    std::atomic<int> s_debugRunTrigger{-1};
    void StoryDebugRunTrigger(int index) { s_debugRunTrigger = index; }
    void RunDebugTrigger()
    {
        int index = s_debugRunTrigger.exchange(-1);
        if (index < 0)
            return;
        auto trig = ::game::script::sEventScript::m_instance;
        auto local = LocalUnit();
        int room = local != nullptr && local->mpScene != nullptr ? local->mpScene->mBaseRoom : -1;
        auto rec = trig != nullptr && room >= 0 ? trig->getTrigInfo(room, index) : nullptr;
        char code[16];
        RoomCode(room, code);
        if (rec == nullptr || rec->mType >= story::kTriggerTypeCount)
        {
            Log("coop: story: test: no trigger %d in %s", index, code);
            return;
        }
        uint32_t r = Hook_EventScriptExec(trig, nullptr, room, index, static_cast<int>(rec->mType));
        Log("coop: story: test: %s T%d (type %u) started as if its condition fired here: %s", code, index, rec->mType, r != 0 ? "running" : "not started");
    }

    void StoryDebugSkip(bool force)
    {
        if (s_escFilter.load() && !force)
        {
            s_escVote = true;
            Log("coop: story: bot skip: this player's skip vote");
            return;
        }
        StoryPressEsc(force ? "bot skip (forced)" : "bot skip");
    }

    void StoryNoteOnlyHostSaves()
    {
        s_saveNote = "only the host saves";
        uint32_t until = NowMs() + kSaveNoteMs;
        s_saveNoteUntil = until == 0 ? 1 : until;
    }

    bool StoryInjectingInput()
    {
        if (!s_escInjectArmed.load())
            return false;
        // The press, plus a moment for the buffered release.
        if (static_cast<int32_t>(s_escInjectUntil.load() + 200 - NowMs()) > 0)
            return true;
        s_escInjectArmed = false;
        return false;
    }

    void StoryFilterKeyboardState(uint32_t size, void* data)
    {
        // Outside a session only an armed injection does anything (the bot's CoopTest 6 skip in a
        // single-player game, #176 tests): s_escFilter is a session's.
        if (size != 256 || data == nullptr || (!StoryInputSession() && !s_escInjectArmed.load()))
            return;
        auto keys = static_cast<uint8_t*>(data);
        bool down = (keys[kDikEscape] & 0x80) != 0;
        if (s_escFilter)
        {
            if (down && !s_escWasDown)
                s_escVote = true;
            keys[kDikEscape] = 0;
        }
        else if (s_doorFilter || s_doorEscHeld)
        {
            // Ready at a together door: Esc is its cancel (not the pause menu). The press that cancelled stays the
            // door's until it is let go: the game doesn't see the rest of it as a new press (the pause menu).
            if (down && !s_escWasDown && s_doorFilter)
                StoryDoorCancel("Esc");
            s_doorEscHeld = down;
            keys[kDikEscape] = 0;
        }
        s_escWasDown = down;
        if (s_escInjectArmed.load() && static_cast<int32_t>(s_escInjectUntil.load() - NowMs()) > 0)
            keys[s_injectKey.load()] = 0x80;
    }

    void StoryFilterPadButtons(uint32_t user, uint16_t* buttons)
    {
        if (buttons == nullptr || user >= 4 || !StoryInputSession())
            return;
        uint16_t down = *buttons & kPadSkipButtons;
        if (s_escFilter)
        {
            if ((down & ~s_padWasDown[user]) != 0)
                s_escVote = true;
            *buttons = static_cast<uint16_t>(*buttons & ~kPadSkipButtons);
        }
        s_padWasDown[user] = down;
        // Ready at a together door: the pad's B (Cancel) is its cancel, held back from the game until it is let go.
        uint16_t b = *buttons & kPadDoorCancel;
        if (s_doorFilter || s_padCancelHeld[user])
        {
            if ((b & ~s_padCancelWasDown[user]) != 0 && s_doorFilter)
                StoryDoorCancel("the pad's B");
            s_padCancelHeld[user] = b != 0;
            *buttons = static_cast<uint16_t>(*buttons & ~kPadDoorCancel);
        }
        s_padCancelWasDown[user] = b;
    }

    void StoryFilterKeyboardData(uint32_t objectSize, void* data, unsigned long* count, uint32_t cap, uint32_t flags)
    {
        // DIDEVICEOBJECTDATA: dwOfs, dwData, dwTimeStamp, dwSequence (+ uAppData when 20 bytes).
        if (count == nullptr || data == nullptr || (objectSize != 16 && objectSize != 20) ||
            (!StoryInputSession() && !s_escInjectArmed.load()))
            return;
        auto bytes = static_cast<uint8_t*>(data);
        unsigned long n = *count;
        if (s_escFilter || s_doorFilter || s_doorEscHeld)
        {
            bool vote = s_escFilter;
            unsigned long kept = 0;
            for (unsigned long i = 0; i < n; i++)
            {
                uint8_t* ev = bytes + static_cast<size_t>(i) * objectSize;
                uint32_t ofs = ReadAt<uint32_t>(ev, 0);
                if (ofs == kDikEscape)
                {
                    bool press = (ReadAt<uint32_t>(ev, 4) & 0x80) != 0;
                    if (press && vote)
                        s_escVote = true;
                    else if (!vote)
                    {
                        if (press && s_doorFilter)
                            StoryDoorCancel("Esc");
                        s_doorEscHeld = press; // its release is the door's too
                    }
                    continue;
                }
                if (kept != i)
                    std::memmove(bytes + static_cast<size_t>(kept) * objectSize, ev, objectSize);
                kept++;
            }
            n = kept;
        }
        // The injected press (then its release once the hold time is over).
        int edges = s_escInjectEdges.load();
        if (edges != 0 && !StoryInjectingInput())
        {
            // The release is left to the next read (or there's no buffered reader at all).
            s_escInjectEdges = 0;
            edges = 0;
        }
        bool pressDue = edges == 2;
        bool releaseDue = edges == 1 && static_cast<int32_t>(s_escInjectUntil.load() - NowMs()) <= 0;
        if ((pressDue || releaseDue) && n < cap)
        {
            uint8_t* ev = bytes + static_cast<size_t>(n) * objectSize;
            std::memset(ev, 0, objectSize);
            WriteAt<uint32_t>(ev, 0, s_injectKey.load());
            WriteAt<uint32_t>(ev, 4, pressDue ? 0x80u : 0u);
            WriteAt<uint32_t>(ev, 8, GetTickCount());
            n++;
            if ((flags & 1) == 0) // not DIGDD_PEEK
                s_escInjectEdges = edges - 1;
        }
        *count = n;
    }

    // Hold to swap (swap.h, coop.cpp): 0 the story lets the players swap characters now, 1 an event holds or plays (the
    // barrier, a pull, a direct playback waiting), 2 a split's roles keep a character where it is (not both Play), 3 a
    // split's roles that can change hands: one character spectates while both units are in the game and the other plays
    // (the Centurion's cage, the basement fall). Not the new game before Billy joins (no Billy to play), the train brake
    // (a waiting role, both in play at their places) or the cable car (the spectator's character is deleted).
    int StorySwapBlocked()
    {
        if (!Opt().story || !GetConfig().session)
            return 0;
        if (s_story == nullptr)
            return 1; // the story session isn't up yet (the join)
        if (s_story->Barrier().Active() || s_pull.has || !s_directWaiting.empty())
            return 1;
        const auto& sp = s_story->Splits();
        story::Role rb = sp.RoleOf(story::kRebecca), bl = sp.RoleOf(story::kBilly);
        if (rb == story::Role::Play && bl == story::Role::Play)
            return 0;
        bool oneOut = (rb == story::Role::Spectate && bl == story::Role::Play) || (rb == story::Role::Play && bl == story::Role::Spectate);
        if (oneOut && (sp.Current() == story::SplitId::Centurion || sp.Current() == story::SplitId::BasementTrapdoor))
            return 3;
        return 2;
    }

    void StorySetLocalCharacter(uint8_t character)
    {
        if (s_story == nullptr)
            return;
        s_story->SetLocalCharacter(character);
        // The roles stay with the characters: whether this player spectates may have changed with its character (a
        // split's roles that changed hands); the triggers' passive side follows it.
        OnRolesChanged("the swap");
    }

    // This player is held at a together door: ready there, or taken through by the other player's run (until the pull).
    bool StoryDoorHeld() { return Active() && ((s_door.active && !s_door.cancelled) || s_doorThroughMs != 0); }

    int StoryDoorLabel()
    {
        if (!Active())
            return 0;
        if (s_door.active && !s_door.cancelled && !s_door.through)
            return 1; // "Waiting for <name>"
        const auto& r = s_story->Doors().Remote();
        if (r.on && !s_door.active && s_doorThroughMs == 0)
            return 2; // "<name> is waiting for you"
        return 0;
    }

    void StoryDoorCancel(const char* why)
    {
        if (!s_doorFilter.load())
            return;
        s_doorCancelWhy = why;
        s_doorCancel = true;
    }

    bool StorySpectating()
    {
        if (!Opt().story || !Opt().sync || !GetConfig().session)
            return false;
        return s_away || StorySplitSpectating();
    }

    void StorySetAway(bool away, bool following)
    {
        following = away && following;
        if (away == s_away && following == s_awayFollow)
            return;
        s_away = away;
        s_awayFollow = following;
        if (s_story != nullptr)
            s_story->Triggers().SetPassive(s_story->Splits().LocalSpectating() || s_away);
        Log("coop: story: this player %s", !away ? "is back (not away)" : following ? "is away: it spectates and follows the other player"
                                                                              : "is away, on its way back to its character's room");
    }

    bool StorySplitSpectating()
    {
        if (!Opt().story || !Opt().sync || !GetConfig().session)
            return false;
        if (s_story != nullptr)
            return s_story->Splits().LocalSpectating();
        // Before the story session starts (the join load): a new game before Billy joins has no
        // Billy unit, so the Billy player starts as a spectator (story flag 98 = 0).
        if (net::GetState() != net::State::Connected || LocalChar() != story::kBilly)
            return false;
        bool spectate = false;
        Guarded([&] { spectate = !GetFlag(story::flags::kPartnerJoined); });
        return spectate;
    }

    void StoryLabelInputs(bool& storyOn, bool& storySpectating, bool& flagsSpectating)
    {
        storyOn = storySpectating = flagsSpectating = false;
        if (!Opt().story || !Opt().sync || !GetConfig().session)
            return;
        if (s_story != nullptr)
        {
            storyOn = true;
            storySpectating = s_story->Splits().LocalSpectating();
            return;
        }
        // No story session while connected: a resync or the join load. The split roles from the flags, as
        // StartStory reads them first (for a new game before Billy joins, as StorySpectating's own fallback).
        if (net::GetState() != net::State::Connected)
            return;
        Guarded([&]
        {
            story::SplitPolicy p(Self(), LocalChar());
            p.FromFlags(GetFlag);
            flagsSpectating = p.LocalSpectating();
        });
    }

    int StorySoloCharacter()
    {
        if (!Opt().story || !Opt().sync || !GetConfig().session || Opt().character == enhanced::coop::PlayerCharacter::Keep)
            return -1;
        story::SplitPolicy splits(Self(), LocalChar());
        bool ok = false;
        Guarded([&] {
            splits.FromFlags(GetFlag);
            ok = true;
        });
        if (!ok)
            return -1;
        return splits.SoloCharacter() == story::kBilly ? 2 : 1;
    }

    bool StorySpectatorDeleted()
    {
        if (!Opt().story || !Opt().sync || !GetConfig().session || s_story == nullptr)
            return false;
        return s_story->Splits().LocalDeletedBySplit();
    }

    bool StorySpectatorIsStoryNpc()
    {
        if (!Opt().story || !Opt().sync || !GetConfig().session)
            return false;
        if (s_story != nullptr)
            return s_story->Splits().LocalIsStoryNpc();
        // Before the story session starts (the join load): from the flags, as StorySpectating.
        bool npc = false;
        Guarded([&]
        {
            story::SplitPolicy p(Self(), LocalChar());
            p.FromFlags(GetFlag);
            npc = p.LocalIsStoryNpc();
        });
        return npc;
    }

    bool StorySoloPlaysOther()
    {
        // Only while there is no story session (the other player dropped, or its join is still loading:
        // the host's capture for a rejoin comes before StartStory); in one, StorySpectating decides.
        if (!Opt().story || !Opt().sync || !GetConfig().session || s_story != nullptr)
            return false;
        bool solo = false;
        Guarded([&]
        {
            story::SplitPolicy p(Self(), LocalChar());
            p.FromFlags(GetFlag);
            solo = p.SoloPlaysOther();
        });
        return solo;
    }

    bool StorySpectatorPlace(int baseRoom, float pos[3], float& yaw)
    {
        if (!Opt().story || !Opt().sync || !GetConfig().session || s_story == nullptr || baseRoom < 0)
            return false;
        return s_story->Splits().SpectatorPlace(static_cast<uint16_t>(baseRoom), pos, yaw);
    }

    bool StoryPeerOutOfWorld()
    {
        if (!Opt().story || !Opt().sync || !GetConfig().session || s_story == nullptr)
            return false;
        return s_story->Splits().PeerOutOfWorld();
    }

    bool StoryTimerFollows() { return Opt().story && Opt().sync && TimerFollows(); }

    bool StoryDeferSyncInbox()
    {
        // Also while a replay waits for its room to become playable: the flags its run set on the
        // other PC (e.g. tr06 T8's "movie 2 seen", flag 73) would make the replayed script exit.
        bool d = s_deferSyncInbox || !s_replayQueue.Empty();
        s_deferSyncInbox = false;
        return d;
    }

    bool StoryLocalDeath(uint8_t character)
    {
        if (!Active())
            return false;
        s_story->GameOver().OnLocalDeath(combat::DeathCause{}, enemy::EnemyNetId{}, NowMs(), s_out);
        Flush();
        Log("coop: story: %s died: game over for both (PlayerDied + GameOver sent)", CharName(character));
        return true;
    }

    int StoryRemoteGameOver(const std::vector<uint8_t>& payload)
    {
        if (!Active())
            return -1;
        combat::GameOver g;
        if (!combat::Decode(payload, g))
            return 0;
        auto action = s_story->GameOver().OnRemoteGameOver(g);
        Log("coop: story: GameOver from the other player (reason %u, %s): %s", static_cast<unsigned>(g.reason), CharName(g.character),
            action == story::GameOverAction::StartGameOver ? "game over here too" : "nothing to do");
        return action == story::GameOverAction::StartGameOver ? 1 : 0;
    }
}
