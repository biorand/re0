#pragma once

// Co-op story sync: wire format (issue #139, milestone M6). Pure C++, no Windows dependency and no
// game memory access. Ids 0x200..0x23F, all on the reliable ordered channel. Integers are
// little-endian; the offsets below are wire offsets. The wiki page Co-op-Network ("Story sync
// (design)") documents the same layout, Co-op ("Story hooks (static)") the game side and
// Billy-and-Rebecca-Splits the story splits (Jan 28 2025 build).
//
// Game side, for reference:
//   trigger scanner   evalRoomTriggers 0x568270 (current scene's room only), once per frame
//   trigger start     0x57F800(room, index, type); condition table 0xD97368 (45 types);
//                     the trigger's subject at +0x0C (0x20000 controlled, 0x30000 partner,
//                     0x10000 any chara, else an arrange record)
//   Demo_Start        0x571890 (op), PlayMovie 0x56E180, EventExec 0x5714C0. An op handler that
//                     returns 0 runs again next frame, so a hold is "return 0 before the original".

#include "net_format.h"
#include "sync_format.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace enhanced::coop::story
{
    using net::Reader;
    using net::Writer;
    using sync::kNoRoom;
    using sync::kRoomCount;
    using sync::Player;

    enum class StoryMessage : uint16_t
    {
        TriggerFired = 0x200,   // a trigger started on the sender's PC (Action / PlayerAuto / RoomAuto)
        EventStart = 0x201,     // guest -> host: proposal (serial 0); host -> guest: the event
        EventReady = 0x202,     // guest -> host: my PC is at the start of the event
        EventDone = 0x203,      // guest -> host: my PC finished the event (end barrier)
        SkipVote = 0x204,       // either way: the sender wants to skip (or withdraws)
        PullRequest = 0x205,    // host -> guest: warp into the event's room (sDoorLoad::request)
        EventRelease = 0x206,   // host -> guest: start / end / skip / cancel, applied together
        SplitDirective = 0x207, // host -> guest: a story split's co-op action and the new roles
        ChoiceResult = 0x208,   // host -> guest: the answer to a script choice (mes with a choice)
        TimerState = 0x209,     // host -> guest: the TimeAttack timer (running, remaining time)
        TimerOp = 0x20A,        // guest -> host: the guest's own script started or ended the timer
        RunsInProgress = 0x20B, // host -> guest, just before a save record: the host's trigger runs and their events so far
        ObjectState = 0x20C,    // either way: a room object after an object op of the sender's own Action run (object_mirror.h)
        ItemFetch = 0x20D,      // either way: the sender's run gives an item to the receiver's character (its item screen)
        Restart = 0x20E,        // either way: a new StorySync on the sender: its seqs start again (StoryRestart)
        DoorReady = 0x20F,      // either way: a together door's ready / cancel / go handshake (DoorHandshake)
        // 0x210..0x23F reserved.
    };
    inline constexpr uint16_t kFirstStoryMessage = 0x200;
    inline constexpr uint16_t kLastStoryMessage = 0x23F;
    inline constexpr bool IsStoryMessage(uint16_t type) { return type >= kFirstStoryMessage && type <= kLastStoryMessage; }

    inline constexpr uint8_t kTriggerTypeCount = 45; // condition table 0xD97368
    inline constexpr uint8_t kNoTrigger = 0xFF;
    inline constexpr uint8_t kNoEntry = 0xFF;

    inline bool ValidPlayer(uint8_t p) { return p <= 1; }
    inline bool ValidRoom(uint16_t room) { return room < kRoomCount; }
    inline bool ValidRoomOrNone(uint16_t room) { return room < kRoomCount || room == kNoRoom; }

    inline float ReadF32(Reader& r)
    {
        uint32_t u = r.U32();
        float f;
        static_assert(sizeof f == sizeof u);
        std::memcpy(&f, &u, sizeof f);
        return f;
    }
    inline void WriteF32(Writer& w, float f)
    {
        uint32_t u;
        std::memcpy(&u, &f, sizeof u);
        w.U32(u);
    }

    // ---- TriggerFired (0x200) ---------------------------------------------------------------------

    // How a trigger is shared (TriggerAuthority, story_sync.h).
    enum class TriggerClass : uint8_t
    {
        Local = 0,      // room setup / camera (types 18, 35, 36), and the built-in rows for this PC's
                        // display, sound and room local flags (story_sync.h): every PC runs its own,
                        // never sent
        Action = 1,     // button / item / door (types 1, 2, 8, 30, 31): runs on the presser's PC
        PlayerAuto = 2, // automatic, about "the controlled character" (types 4/5 with 0x20000, 6):
                        // runs on the PC of the player it is about
        RoomAuto = 3,   // every other automatic trigger (flags, timers, enemies, objects, partner,
                        // either character): runs on the room owner's PC
        PartnerOnly = 4, // its effects are only on the AI partner (placement, pose, weapon: tr00 T4
                         // keeps the partner at the brake panel; EventProc 33/34/35 pose a partner
                         // left behind): with a network partner (the other player) it runs on
                         // neither PC; never sent
    };

    // A trigger started on the sender's PC (0x57F800 went ahead). The receiver replays it with
    // 0x57F800(room, index, type) if its own player is in `room`.
    //
    // Wire layout (16 bytes):
    //   0x00 u32  seq           sender's trigger sequence (+1 per TriggerFired, from 1)
    //   0x04 u16  room
    //   0x06 u8   index         trigger index in the room (0x57FD70)
    //   0x07 u8   type          condition type (0..44)
    //   0x08 u8   who           Player whose PC fired it (0 host, 1 guest)
    //   0x09 u8   cls           TriggerClass
    //   0x0A u16  reserved
    //   0x0C u32  subject       the trigger's +0x0C
    struct TriggerFired
    {
        uint32_t seq = 0;
        uint16_t room = kNoRoom;
        uint8_t index = 0;
        uint8_t type = 0;
        Player who = Player::Host;
        TriggerClass cls = TriggerClass::RoomAuto;
        uint32_t subject = 0;
    };
    inline size_t EncodedSize(const TriggerFired&) { return 16; }
    inline void Write(Writer& w, const TriggerFired& m)
    {
        w.U32(m.seq);
        w.U16(m.room);
        w.U8(m.index);
        w.U8(m.type);
        w.U8(static_cast<uint8_t>(m.who));
        w.U8(static_cast<uint8_t>(m.cls));
        w.U16(0);
        w.U32(m.subject);
    }
    inline bool Read(Reader& r, TriggerFired& m)
    {
        m.seq = r.U32();
        m.room = r.U16();
        m.index = r.U8();
        m.type = r.U8();
        uint8_t who = r.U8();
        uint8_t cls = r.U8();
        r.U16();
        m.subject = r.U32();
        m.who = static_cast<Player>(who);
        m.cls = static_cast<TriggerClass>(cls);
        // Local triggers are never sent.
        return r.Ok() && m.seq != 0 && ValidRoom(m.room) && m.type < kTriggerTypeCount && ValidPlayer(who) && cls >= 1 && cls <= 3;
    }

    // ---- EventStart (0x201) -----------------------------------------------------------------------

    enum class EventKind : uint8_t
    {
        Demo = 1,      // Demo_Start 0x571890 (in-engine cutscene, phase 10)
        Movie = 2,     // PlayMovie 0x56E180 (pre-rendered)
        EventExec = 3, // EventExec 0x5714C0 (forks a script thread; announced, never held)
        AfterDemo = 4, // the op after a demo returns, when the end barrier is its own hook
    };
    inline bool ValidKind(uint8_t k) { return k >= 1 && k <= 4; }

    // An event (demo, movie...) reached on a PC. From the guest it is a proposal (serial 0, the
    // guest's own `proposal` number); the host answers with the event under its serial, which both
    // PCs then use. From the host it is the event itself.
    //
    // Wire layout (40 bytes):
    //   0x00 u32  serial        host-assigned event serial (from 1); 0 = guest proposal
    //   0x04 u32  proposal      proposer's own number (from 1), echoed by the host
    //   0x08 u8   kind          EventKind
    //   0x09 u8   proposer      Player whose script reached the op
    //   0x0A u16  room          room the op runs in
    //   0x0C u32  id            demo / movie id (EventExec: the forked script's id)
    //   0x10 u32  scriptPos     the op's offset in its script (with room + id: the event key)
    //   0x14 u16  triggerRoom   trigger whose script reached the op (kNoRoom: unknown)
    //   0x16 u8   triggerIndex  (0xFF: unknown)
    //   0x17 u8   ordinal       which event op of its trigger's run this is (1 = the first; 0 unknown).
    //                           Two PCs whose scripts branch by character (PlayerCheck) reach
    //                           different ops (ch03 T6: Demo 82 for Rebecca, 81 for Billy): with
    //                           the same trigger and ordinal they are the same event.
    //   0x18 f32  pos[3]        proposer's position (where a pulled player is put)
    //   0x24 f32  yaw
    struct EventStart
    {
        uint32_t serial = 0;
        uint32_t proposal = 0;
        EventKind kind = EventKind::Demo;
        Player proposer = Player::Host;
        uint16_t room = kNoRoom;
        uint32_t id = 0;
        uint32_t scriptPos = 0;
        uint16_t triggerRoom = kNoRoom;
        uint8_t triggerIndex = kNoTrigger;
        uint8_t ordinal = 0;
        float pos[3] = {};
        float yaw = 0;
    };
    inline size_t EncodedSize(const EventStart&) { return 40; }
    inline void Write(Writer& w, const EventStart& m)
    {
        w.U32(m.serial);
        w.U32(m.proposal);
        w.U8(static_cast<uint8_t>(m.kind));
        w.U8(static_cast<uint8_t>(m.proposer));
        w.U16(m.room);
        w.U32(m.id);
        w.U32(m.scriptPos);
        w.U16(m.triggerRoom);
        w.U8(m.triggerIndex);
        w.U8(m.ordinal);
        for (float p : m.pos)
            WriteF32(w, p);
        WriteF32(w, m.yaw);
    }
    inline bool Read(Reader& r, EventStart& m)
    {
        m.serial = r.U32();
        m.proposal = r.U32();
        uint8_t kind = r.U8();
        uint8_t proposer = r.U8();
        m.room = r.U16();
        m.id = r.U32();
        m.scriptPos = r.U32();
        m.triggerRoom = r.U16();
        m.triggerIndex = r.U8();
        m.ordinal = r.U8();
        for (float& p : m.pos)
            p = ReadF32(r);
        m.yaw = ReadF32(r);
        m.kind = static_cast<EventKind>(kind);
        m.proposer = static_cast<Player>(proposer);
        bool finite = std::isfinite(m.pos[0]) && std::isfinite(m.pos[1]) && std::isfinite(m.pos[2]) && std::isfinite(m.yaw);
        return r.Ok() && ValidKind(kind) && ValidPlayer(proposer) && ValidRoom(m.room) && ValidRoomOrNone(m.triggerRoom) && m.proposal != 0 &&
               finite;
    }

    // ---- EventReady (0x202), EventDone (0x203) ----------------------------------------------------

    enum class ReadyMode : uint8_t
    {
        Script = 1, // this PC's own script is held at the op (it will run the op itself)
        Direct = 2, // no local script reached the op: the glue plays the demo / movie itself
    };

    // Wire layout (8 bytes): 0x00 u32 serial, 0x04 u8 who (Player), 0x05 u8 mode (ReadyMode),
    // 0x06 u16 room the sender is in.
    struct EventReady
    {
        uint32_t serial = 0;
        Player who = Player::Guest;
        ReadyMode mode = ReadyMode::Script;
        uint16_t room = kNoRoom;
    };
    inline size_t EncodedSize(const EventReady&) { return 8; }
    inline void Write(Writer& w, const EventReady& m)
    {
        w.U32(m.serial);
        w.U8(static_cast<uint8_t>(m.who));
        w.U8(static_cast<uint8_t>(m.mode));
        w.U16(m.room);
    }
    inline bool Read(Reader& r, EventReady& m)
    {
        m.serial = r.U32();
        uint8_t who = r.U8();
        uint8_t mode = r.U8();
        m.room = r.U16();
        m.who = static_cast<Player>(who);
        m.mode = static_cast<ReadyMode>(mode);
        return r.Ok() && m.serial != 0 && ValidPlayer(who) && (mode == 1 || mode == 2) && ValidRoomOrNone(m.room);
    }

    // Wire layout (8 bytes): 0x00 u32 serial, 0x04 u8 who (Player), 0x05 u8 skipped (0/1: the
    // sender's playback ended by a skip), 0x06 u16 reserved.
    struct EventDone
    {
        uint32_t serial = 0;
        Player who = Player::Guest;
        bool skipped = false;
    };
    inline size_t EncodedSize(const EventDone&) { return 8; }
    inline void Write(Writer& w, const EventDone& m)
    {
        w.U32(m.serial);
        w.U8(static_cast<uint8_t>(m.who));
        w.U8(m.skipped ? 1 : 0);
        w.U16(0);
    }
    inline bool Read(Reader& r, EventDone& m)
    {
        m.serial = r.U32();
        uint8_t who = r.U8();
        uint8_t skipped = r.U8();
        r.U16();
        m.who = static_cast<Player>(who);
        m.skipped = skipped != 0;
        return r.Ok() && m.serial != 0 && ValidPlayer(who) && skipped <= 1;
    }

    // ---- SkipVote (0x204) -------------------------------------------------------------------------

    // Wire layout (8 bytes): 0x00 u32 serial, 0x04 u8 who (Player), 0x05 u8 vote (1 skip,
    // 0 withdraw), 0x06 u16 reserved.
    struct SkipVote
    {
        uint32_t serial = 0;
        Player who = Player::Guest;
        bool skip = true;
    };
    inline size_t EncodedSize(const SkipVote&) { return 8; }
    inline void Write(Writer& w, const SkipVote& m)
    {
        w.U32(m.serial);
        w.U8(static_cast<uint8_t>(m.who));
        w.U8(m.skip ? 1 : 0);
        w.U16(0);
    }
    inline bool Read(Reader& r, SkipVote& m)
    {
        m.serial = r.U32();
        uint8_t who = r.U8();
        uint8_t vote = r.U8();
        r.U16();
        m.who = static_cast<Player>(who);
        m.skip = vote != 0;
        return r.Ok() && m.serial != 0 && ValidPlayer(who) && vote <= 1;
    }

    // ---- PullRequest (0x205) ----------------------------------------------------------------------

    enum class PullReason : uint8_t
    {
        Event = 1, // an event needs both players in its room
        Split = 2, // a split / rejoin puts the player there (SubMove)
    };

    // Warp the receiver's player into `room` before an event (the glue uses sDoorLoad::request).
    // `entry` is the door entry to arrive at; kNoEntry: arrive at pos/yaw (the other player's).
    //
    // Wire layout (24 bytes):
    //   0x00 u32  serial        event serial (0 for a split pull)
    //   0x04 u16  room
    //   0x06 u8   entry         kNoEntry = use pos
    //   0x07 u8   reason        PullReason
    //   0x08 f32  pos[3]
    //   0x14 f32  yaw
    struct PullRequest
    {
        uint32_t serial = 0;
        uint16_t room = kNoRoom;
        uint8_t entry = kNoEntry;
        PullReason reason = PullReason::Event;
        float pos[3] = {};
        float yaw = 0;
    };
    inline size_t EncodedSize(const PullRequest&) { return 24; }
    inline void Write(Writer& w, const PullRequest& m)
    {
        w.U32(m.serial);
        w.U16(m.room);
        w.U8(m.entry);
        w.U8(static_cast<uint8_t>(m.reason));
        for (float p : m.pos)
            WriteF32(w, p);
        WriteF32(w, m.yaw);
    }
    inline bool Read(Reader& r, PullRequest& m)
    {
        m.serial = r.U32();
        m.room = r.U16();
        m.entry = r.U8();
        uint8_t reason = r.U8();
        for (float& p : m.pos)
            p = ReadF32(r);
        m.yaw = ReadF32(r);
        m.reason = static_cast<PullReason>(reason);
        bool finite = std::isfinite(m.pos[0]) && std::isfinite(m.pos[1]) && std::isfinite(m.pos[2]) && std::isfinite(m.yaw);
        return r.Ok() && ValidRoom(m.room) && (reason == 1 || reason == 2) && finite;
    }

    // ---- EventRelease (0x206) ---------------------------------------------------------------------

    enum class ReleasePhase : uint8_t
    {
        Start = 1,  // play the event (both PCs at once)
        End = 2,    // both finished: continue the scripts
        Skip = 3,   // skip the event (vote passed): skip the demo / movie on both PCs
        Cancel = 4, // abandoned (the proposal was superseded): free the hold, run as single-player
    };

    // Wire layout (8 bytes): 0x00 u32 serial, 0x04 u8 phase (ReleasePhase), 0x05 u8 flags (bit 0:
    // released without the guest being ready, i.e. on a timeout), 0x06 u16 reserved.
    struct EventRelease
    {
        uint32_t serial = 0;
        ReleasePhase phase = ReleasePhase::Start;
        bool timedOut = false;
    };
    inline size_t EncodedSize(const EventRelease&) { return 8; }
    inline void Write(Writer& w, const EventRelease& m)
    {
        w.U32(m.serial);
        w.U8(static_cast<uint8_t>(m.phase));
        w.U8(m.timedOut ? 1 : 0);
        w.U16(0);
    }
    inline bool Read(Reader& r, EventRelease& m)
    {
        m.serial = r.U32();
        uint8_t phase = r.U8();
        uint8_t flags = r.U8();
        r.U16();
        m.phase = static_cast<ReleasePhase>(phase);
        m.timedOut = (flags & 1) != 0;
        return r.Ok() && m.serial != 0 && phase >= 1 && phase <= 4 && flags <= 1;
    }

    // ---- SplitDirective (0x207) ---------------------------------------------------------------------

    // Story splits of the Normal campaign (Billy-and-Rebecca-Splits, section 3), plus the
    // non-story ops SplitPolicy knows.
    enum class SplitId : uint8_t
    {
        None = 0,
        PreJoin = 1,          // #1  tr07: solo Rebecca until tr0f T4
        TrainPartner = 2,     // #2  tr0f T4: Billy joins
        TrainBrake = 3,       // #3  tr00 T3 -> tr0a T4/T5
        TrainCrash = 4,       // #4  tr00 T2 -> sh1e
        Centurion = 5,        // #5  sh1d T8 / T15
        CenturionDead = 6,    // #6  sh1d T9
        BasementTrapdoor = 7, // #7  dm0b T5 -> dm02 T5
        BasementRescue = 8,   // #8  dm05 T5
        CableCar = 9,         // #9  ch03 T2 (SubDelete)
        PlantReunion = 10,    // #10 pl0f T4
        QueenLeech2 = 11,     // #11 pl18 T2
        PuzzleTraceOff = 20,  // section 4: TraceOff at lifts / hookshots / zone splits
        CoopGate = 21,        // section 5: SubAreaCheck / TraceCheck gates
    };
    inline bool ValidSplit(uint8_t s) { return s <= 11 || s == 20 || s == 21; }

    // Script ops that change who is in play (opcode in brackets).
    enum class SplitOp : uint8_t
    {
        None = 0,
        CharChange = 1,   // 0x07E
        CharChange2 = 2,  // 0x080
        TraceOff = 3,     // 0x084
        TraceOn = 4,      // 0x085
        SubMove = 5,      // 0x094
        SubDelete = 6,    // 0x0CE
        SubPause = 7,     // partner pause
        SubContinue = 8,  // partner continue
        SubAreaCheck = 9, // 0x083
        TraceCheck = 10,  // 0x086
        TimeAttack = 11,  // 0x090
        TimeAttackEnd = 12, // 0x091
        GameOver = 13,    // GameOver op
        Start = 14,       // not an op: state at the start of a new game (and after loading a save)
    };
    inline bool ValidOp(uint8_t op) { return op <= 14; }

    // What co-op does instead of the single-player op.
    enum class CoopAction : uint8_t
    {
        RunAsIs = 0,     // let the op run unchanged
        KeepOwn = 1,     // skip the op: each PC keeps its own character (CharChange / CharChange2)
        Skip = 2,        // skip the op: meaningless with two human players (TraceOff / TraceOn)
        SpectateBegin = 3, // the `spectator` character leaves play: its player spectates
        SpectateEnd = 4,   // the spectator's character is back: its player plays again
        PullOther = 5,   // SubMove: pull the other player to the op's room (PullRequest, reason Split)
        BothPresent = 6, // a gate: true only when both players are in the room (SubAreaCheck)
        HostTimer = 7,   // TimeAttack / TimeAttackEnd: the op runs; the host's timer is the real one (TimerSync)
        EndBoth = 8,     // GameOver: ends the game on both PCs (GameOverPolicy)
        NotFollowing = 9, // TraceCheck: 0. The other player never follows this PC's player through a door (team mode)
        BothReady = 10,   // a together door's gate: both players actioned the door (TogetherDoors, DoorHandshake)
        GatherHere = 11,  // SubAreaCheck that waits for the partner: BothPresent, and the other player is pulled in
    };
    // 10 and 11 never go out (their rows change no roles, and only role changes send a directive): a directive
    // keeps 0..9 (no format change, no protocol bump).
    inline bool ValidAction(uint8_t a) { return a <= 9; }

    enum class Role : uint8_t
    {
        Unchanged = 0, // the op doesn't change this character's role
        Play = 1,      // the player controls their character
        Spectate = 2,  // the character is out of play; the player watches the other one
        Wait = 3,      // the character stays put where the story leaves it (story wait / confined)
    };
    inline bool ValidRole(uint8_t r) { return r <= 3; }

    enum class DirectivePhase : uint8_t
    {
        Apply = 1, // the op just ran on the host (or the guest's op was confirmed)
        State = 2, // current roles, sent on connect / after a load (no op ran)
    };

    // Wire layout (16 bytes):
    //   0x00 u32  seq           host's directive sequence (+1 each, from 1)
    //   0x04 u8   split         SplitId
    //   0x05 u8   op            SplitOp
    //   0x06 u16  room          room of the op (kNoRoom for State)
    //   0x08 u8   trigger       trigger index (0xFF: any / none)
    //   0x09 u8   action        CoopAction
    //   0x0A u8   rebecca       Role of Rebecca after the op
    //   0x0B u8   billy         Role of Billy after the op
    //   0x0C u8   phase         DirectivePhase
    //   0x0D u8   endsAt        SplitId that ends the spectate / wait (0: none)
    //   0x0E u16  reserved
    struct SplitDirective
    {
        uint32_t seq = 0;
        SplitId split = SplitId::None;
        SplitOp op = SplitOp::None;
        uint16_t room = kNoRoom;
        uint8_t trigger = kNoTrigger;
        CoopAction action = CoopAction::RunAsIs;
        Role rebecca = Role::Unchanged;
        Role billy = Role::Unchanged;
        DirectivePhase phase = DirectivePhase::Apply;
        SplitId endsAt = SplitId::None;
    };
    inline size_t EncodedSize(const SplitDirective&) { return 16; }
    inline void Write(Writer& w, const SplitDirective& m)
    {
        w.U32(m.seq);
        w.U8(static_cast<uint8_t>(m.split));
        w.U8(static_cast<uint8_t>(m.op));
        w.U16(m.room);
        w.U8(m.trigger);
        w.U8(static_cast<uint8_t>(m.action));
        w.U8(static_cast<uint8_t>(m.rebecca));
        w.U8(static_cast<uint8_t>(m.billy));
        w.U8(static_cast<uint8_t>(m.phase));
        w.U8(static_cast<uint8_t>(m.endsAt));
        w.U16(0);
    }
    inline bool Read(Reader& r, SplitDirective& m)
    {
        m.seq = r.U32();
        uint8_t split = r.U8();
        uint8_t op = r.U8();
        m.room = r.U16();
        m.trigger = r.U8();
        uint8_t action = r.U8();
        uint8_t rebecca = r.U8();
        uint8_t billy = r.U8();
        uint8_t phase = r.U8();
        uint8_t endsAt = r.U8();
        r.U16();
        m.split = static_cast<SplitId>(split);
        m.op = static_cast<SplitOp>(op);
        m.action = static_cast<CoopAction>(action);
        m.rebecca = static_cast<Role>(rebecca);
        m.billy = static_cast<Role>(billy);
        m.phase = static_cast<DirectivePhase>(phase);
        m.endsAt = static_cast<SplitId>(endsAt);
        return r.Ok() && m.seq != 0 && ValidSplit(split) && ValidOp(op) && ValidRoomOrNone(m.room) && ValidAction(action) &&
               ValidRole(rebecca) && ValidRole(billy) && (phase == 1 || phase == 2) && ValidSplit(endsAt);
    }

    // ---- ChoiceResult (0x208) ----------------------------------------------------------------------

    // The host's answer to a script choice (a `mes` whose answer the script switches on: tr00 T3 "Who
    // will stay behind?"). The guest's copy of the script waits at the same op and takes this answer.
    //
    // Wire layout (8 bytes):
    //   0x00 u16  room
    //   0x02 u8   trigger
    //   0x03 u8   reserved (0)
    //   0x04 i32  answer        the op's result (thread +0x30): the chosen row, 1-based; 0 cancelled
    struct ChoiceResult
    {
        uint16_t room = kNoRoom;
        uint8_t trigger = kNoTrigger;
        int32_t answer = 0;
    };
    inline size_t EncodedSize(const ChoiceResult&) { return 8; }
    inline void Write(Writer& w, const ChoiceResult& m)
    {
        w.U16(m.room);
        w.U8(m.trigger);
        w.U8(0);
        w.U32(static_cast<uint32_t>(m.answer));
    }
    inline bool Read(Reader& r, ChoiceResult& m)
    {
        m.room = r.U16();
        m.trigger = r.U8();
        r.U8();
        m.answer = static_cast<int32_t>(r.U32());
        return r.Ok() && ValidRoom(m.room) && m.trigger != kNoTrigger && m.answer >= 0 && m.answer < 16;
    }

    // ---- ItemFetch (0x20D) ---------------------------------------------------------------------------

    // The sender's own Action run gives an item to the other character after a skipped CharChange2 (KeepOwn: in
    // single-player control goes to the partner, whose item screen opens: pl0c T4 / T5, the partner on the lift
    // fetches item 76). The receiver's player is that character: its PC opens its own item screen for the item
    // (Sub_ReadyGet, Sub, Sub_GetResult on a private script thread) and answers with a ChoiceResult for (room,
    // trigger), which the sender's run takes at its Sub_GetResult. The item goes into the receiver's own bag, so the
    // bag sync carries it to the sender like any pickup.
    //
    // Wire layout (8 bytes):
    //   0x00 u16  room          the sender's trigger room (the ChoiceResult's)
    //   0x02 u8   trigger
    //   0x03 u8   reserved (0)
    //   0x04 u16  item          the item id (Sub_ReadyGet's first argument)
    //   0x06 i16  count
    struct ItemFetch
    {
        uint16_t room = kNoRoom;
        uint8_t trigger = kNoTrigger;
        uint16_t item = 0;
        int16_t count = 0;
    };
    inline size_t EncodedSize(const ItemFetch&) { return 8; }
    inline void Write(Writer& w, const ItemFetch& m)
    {
        w.U16(m.room);
        w.U8(m.trigger);
        w.U8(0);
        w.U16(m.item);
        w.U16(static_cast<uint16_t>(m.count));
    }
    inline bool Read(Reader& r, ItemFetch& m)
    {
        m.room = r.U16();
        m.trigger = r.U8();
        r.U8();
        m.item = r.U16();
        m.count = static_cast<int16_t>(r.U16());
        return r.Ok() && ValidRoom(m.room) && m.trigger != kNoTrigger && m.item != 0 && m.item < 256 && m.count > 0;
    }

    // ---- Restart (0x20E) -----------------------------------------------------------------------------
    // Open items day (16 Dec 2026): the story session on one PC is made anew while the other PC's goes on, on the same
    // connection (the guest's Quit to title and rejoin, an F5 Resync: only the guest's story restarts). A new StorySync
    // posts it before anything else (SetConnected); the receiver forgets the seqs it took from the sender's old one
    // (TriggerFired, SplitDirective; the host's TimerOp ack, the guest's TimerState seq). Before it the host dropped the
    // new guest's first TriggerFired, SplitDirective and TimerOp as duplicates: a lost TimeAttackEnd ran the host's
    // timer out (a game over on both).
    //   0x00 u32 reserved (0)
    struct StoryRestart
    {
    };
    inline size_t EncodedSize(const StoryRestart&) { return 4; }
    inline void Write(Writer& w, const StoryRestart&) { w.U32(0); }
    inline bool Read(Reader& r, StoryRestart&)
    {
        r.U32();
        return r.Ok();
    }

    // ---- DoorReady (0x20F) -----------------------------------------------------------------------------
    // Ted, 17 Dec 2026 ("like RE5"): a door both players must go through together (TogetherDoors) goes once both
    // have actioned it. The first player to action it is ready there and waits (it can cancel); the other one
    // actions the same door; then both go through. The host decides: with both ready it sends Go, the guest
    // answers GoAck while still ready (it can't cancel after that) or Cancel (it cancelled meanwhile: the host waits
    // on), and the host's run goes through the door, pulling the guest through it (PullRequest with the entry).
    //   0x00 u16 room       the door trigger's room (base room)
    //   0x02 u8  trigger
    //   0x03 u8  signal     1 Ready, 2 Cancel, 3 Go (host -> guest), 4 GoAck (guest -> host)
    //   0x04 u16 serial     Go / GoAck: the host's go serial; 0 otherwise
    //   0x06 u16 reserved (0)
    enum class DoorSignal : uint8_t
    {
        Ready = 1,
        Cancel = 2,
        Go = 3,
        GoAck = 4,
    };
    struct DoorReady
    {
        uint16_t room = kNoRoom;
        uint8_t trigger = kNoTrigger;
        DoorSignal signal = DoorSignal::Ready;
        uint16_t serial = 0;
    };
    inline size_t EncodedSize(const DoorReady&) { return 8; }
    inline void Write(Writer& w, const DoorReady& m)
    {
        w.U16(m.room);
        w.U8(m.trigger);
        w.U8(static_cast<uint8_t>(m.signal));
        w.U16(m.serial);
        w.U16(0);
    }
    inline bool Read(Reader& r, DoorReady& m)
    {
        m.room = r.U16();
        m.trigger = r.U8();
        uint8_t s = r.U8();
        m.signal = static_cast<DoorSignal>(s);
        m.serial = r.U16();
        r.U16();
        return r.Ok() && ValidRoom(m.room) && m.trigger != kNoTrigger && s >= 1 && s <= 4;
    }

    // ---- TimerState (0x209) / TimerOp (0x20A) ------------------------------------------------------

    // The TimeAttack timer (script manager *0xDCBEBC: +0x2C f32 remaining in 30 Hz ticks, -1.0 =
    // stopped; +0x64 i32 mode, 1 = not drawn). The host's timer is the real one; the guest's only
    // shows the host's (TimerSync, story_sync.h).
    inline constexpr float kTimerTicksPerSecond = 30.0f;
    inline constexpr float kTimerMaxTicks = 30.0f * 3600.0f; // an hour; the game's longest is 5:00

    // "m:ss.t" for the logs, rounded to tenths first (8999.5 ticks is "5:00.0", not "4:60.0");
    // "stopped" below 0.
    inline void FormatTimerTicks(float ticks, char* out, size_t size)
    {
        if (ticks < 0.0f)
        {
            std::snprintf(out, size, "stopped");
            return;
        }
        long tenths = static_cast<long>(ticks / kTimerTicksPerSecond * 10.0f + 0.5f);
        std::snprintf(out, size, "%ld:%02ld.%ld", tenths / 600, (tenths / 10) % 60, tenths % 10);
    }

    enum TimerFlags : uint8_t
    {
        kTimerRunning = 0x01, // +0x2C >= 0
        kTimerTicking = 0x02, // the host's timer counted down since its previous TimerState
        kTimerExpired = 0x04, // it stopped by running out on the host (its cond-18 trigger fired)
        kTimerFlagMask = 0x07,
    };

    // Wire layout (20 bytes; protocol 5 added hostMs):
    //   0x00 u32  seq          1, 2, ... (a state older than the last one is dropped)
    //   0x04 u32  ackOp        the last TimerOp seq the host applied (0 = none)
    //   0x08 f32  ticks        remaining; < 0 when stopped
    //   0x0C u8   flags        TimerFlags
    //   0x0D u8   mode         +0x64
    //   0x0E u16  reserved (0)
    //   0x10 u32  hostMs       the host's clock when it read `ticks` (M13: the guest ages the state
    //                          by it, not by its arrival; a reliable state held behind a resend
    //                          arrives late)
    struct TimerState
    {
        uint32_t seq = 0;
        uint32_t ackOp = 0;
        float ticks = -1.0f;
        uint8_t flags = 0;
        uint8_t mode = 0;
        uint32_t hostMs = 0;

        bool Running() const { return (flags & kTimerRunning) != 0; }
        bool Ticking() const { return (flags & kTimerTicking) != 0; }
        bool Expired() const { return (flags & kTimerExpired) != 0; }
    };
    inline size_t EncodedSize(const TimerState&) { return 20; }
    inline void Write(Writer& w, const TimerState& m)
    {
        w.U32(m.seq);
        w.U32(m.ackOp);
        WriteF32(w, m.ticks);
        w.U8(m.flags);
        w.U8(m.mode);
        w.U16(0);
        w.U32(m.hostMs);
    }
    inline bool Read(Reader& r, TimerState& m)
    {
        m.seq = r.U32();
        m.ackOp = r.U32();
        m.ticks = ReadF32(r);
        m.flags = r.U8();
        m.mode = r.U8();
        r.U16();
        m.hostMs = r.U32();
        if (!r.Ok() || m.seq == 0 || (m.flags & ~kTimerFlagMask) != 0 || !std::isfinite(m.ticks) || m.ticks > kTimerMaxTicks)
            return false;
        // Running exactly when the ticks say so; a stopped timer doesn't tick.
        return m.Running() ? m.ticks >= 0.0f : (m.ticks < 0.0f && !m.Ticking());
    }

    enum class TimerOpKind : uint8_t
    {
        Start = 1, // TimeAttack n, k: starts only a stopped timer (0x56AB70)
        End = 2,   // TimeAttackEnd: stops it (0x56AC60)
    };

    // Wire layout (12 bytes):
    //   0x00 u32  seq          1, 2, ...
    //   0x04 u8   kind         TimerOpKind
    //   0x05 u8   mode         Start: k (+0x64); End: 0
    //   0x06 u16  reserved (0)
    //   0x08 i32  ticks        Start: n (1..kTimerMaxTicks); End: 0
    struct TimerOp
    {
        uint32_t seq = 0;
        TimerOpKind kind = TimerOpKind::End;
        uint8_t mode = 0;
        int32_t ticks = 0;
    };
    inline size_t EncodedSize(const TimerOp&) { return 12; }
    inline void Write(Writer& w, const TimerOp& m)
    {
        w.U32(m.seq);
        w.U8(static_cast<uint8_t>(m.kind));
        w.U8(m.mode);
        w.U16(0);
        w.U32(static_cast<uint32_t>(m.ticks));
    }
    inline bool Read(Reader& r, TimerOp& m)
    {
        m.seq = r.U32();
        uint8_t kind = r.U8();
        m.mode = r.U8();
        r.U16();
        m.ticks = static_cast<int32_t>(r.U32());
        m.kind = static_cast<TimerOpKind>(kind);
        if (!r.Ok() || m.seq == 0)
            return false;
        if (kind == static_cast<uint8_t>(TimerOpKind::Start))
            return m.ticks > 0 && m.ticks <= static_cast<int32_t>(kTimerMaxTicks);
        return kind == static_cast<uint8_t>(TimerOpKind::End) && m.ticks == 0 && m.mode == 0;
    }

    // ---- RunsInProgress (0x20B) ---------------------------------------------------------------------

    // A save record holds no script threads: the guest's load starts the room's triggers again from
    // their first op, and a run the host is in the middle of plays its events a second time on the guest
    // (pl18 T2's Movie 34 after a resync or rejoin during the Queen Leech fight). So the host sends, just
    // ahead of the record, each trigger run it is in and how many event ops (Demo_Start / PlayMovie, the
    // barrier's ordinals) that run has reached, and where its thread is; the guest's new run of that
    // trigger goes on from there (or, if either thread is in a subroutine, skips those events).
    //
    // Wire layout: u8 count (0..kMaxRunsInProgress), then per run (12 bytes): u16 room, u8 trigger index,
    // u8 events, u32 pc (the op the host's thread is at; kNoPc when it is in a subroutine), u32 lastEventPc
    // (the pc of the last event op it counted; kNoPc for none).
    inline constexpr size_t kMaxRunsInProgress = 8; // sEventScript's thread count
    inline constexpr uint32_t kNoPc = 0xFFFFFFFFu;
    struct RunInProgress
    {
        uint16_t room = 0;
        uint8_t trigger = 0;
        uint8_t events = 0;
        uint32_t pc = kNoPc;
        uint32_t lastEventPc = kNoPc;
    };
    struct RunsInProgress
    {
        std::vector<RunInProgress> runs;
    };
    inline size_t EncodedSize(const RunsInProgress& m) { return 1 + 12 * m.runs.size(); }
    inline void Write(Writer& w, const RunsInProgress& m)
    {
        w.U8(static_cast<uint8_t>(m.runs.size()));
        for (const auto& r : m.runs)
        {
            w.U16(r.room);
            w.U8(r.trigger);
            w.U8(r.events);
            w.U32(r.pc);
            w.U32(r.lastEventPc);
        }
    }
    inline bool Read(Reader& r, RunsInProgress& m)
    {
        size_t n = r.U8();
        if (!r.Ok() || n > kMaxRunsInProgress)
            return false;
        m.runs.clear();
        for (size_t i = 0; i < n; i++)
        {
            RunInProgress x;
            x.room = r.U16();
            x.trigger = r.U8();
            x.events = r.U8();
            x.pc = r.U32();
            x.lastEventPc = r.U32();
            if (!r.Ok() || !ValidRoom(x.room) || x.trigger == kNoTrigger)
                return false;
            m.runs.push_back(x);
        }
        return true;
    }

    // ---- Encode / decode --------------------------------------------------------------------------

    template <class T>
    std::vector<uint8_t> Encode(const T& m)
    {
        std::vector<uint8_t> out(EncodedSize(m));
        Writer w(out.data(), out.size());
        Write(w, m);
        if (w.Size() < out.size()) // only ever shrinks (GCC 14 warns about a growing resize it can't rule out)
            out.resize(w.Size());
        return out;
    }
    template <class T>
    bool Decode(const uint8_t* data, size_t size, T& m)
    {
        Reader r(data, size);
        return Read(r, m) && r.Ok() && r.Remaining() == 0;
    }
    template <class T>
    bool Decode(const std::vector<uint8_t>& data, T& m)
    {
        return Decode(data.data(), data.size(), m);
    }
    template <class T>
    void Post(sync::Outbox& out, StoryMessage type, const T& m)
    {
        out.push_back(sync::OutMessage{static_cast<uint16_t>(type), Encode(m)});
    }
}
