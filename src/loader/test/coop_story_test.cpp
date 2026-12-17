// Co-op story sync (story_format.h, story_sync.h): wire formats, the trigger authority, the event
// barrier (two simulated peers over an ordered link with latency), the split table and roles, and
// the game over policy.

#include "enhanced/coop/clock.h"
#include "enhanced/coop/pose_pending.h"
#include "enhanced/coop/combat_format.h"
#include "enhanced/coop/script_walk.h"
#include "enhanced/coop/story_format.h"
#include "enhanced/coop/story_sync.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <set>
#include <vector>

namespace
{
    int g_failures = 0;

    void Check(bool cond, const char* expr, int line)
    {
        if (!cond)
        {
            std::fprintf(stderr, "FAIL (line %d): %s\n", line, expr);
            ++g_failures;
        }
    }
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

using namespace enhanced::coop;
using namespace enhanced::coop::story;
using sync::Outbox;
using sync::Player;

namespace
{
    // `ms` of game frames (16 ms each) after `now`, each ending with the glue's Update; returns the new time. The trigger
    // dedupe window counts frames (TriggerAuthority::Clock: one frame at most maxFrameMs), so a jump stands for one stall.
    uint32_t RunFrames(TriggerAuthority& ta, uint32_t now, uint32_t ms)
    {
        for (uint32_t e = 0; e < ms; e += 16)
            ta.Update(now += 16);
        return now;
    }

    // ---- Wire formats -----------------------------------------------------------------------------

    template <class T>
    bool RoundTrip(const T& m, T& back, size_t expectSize)
    {
        std::vector<uint8_t> bytes = Encode(m);
        if (bytes.size() != expectSize || bytes.size() != EncodedSize(m))
            return false;
        if (!Decode(bytes, back))
            return false;
        // Truncated and padded payloads are refused.
        T tmp;
        for (size_t n = 0; n < bytes.size(); n++)
            if (Decode(bytes.data(), n, tmp))
                return false;
        std::vector<uint8_t> padded = bytes;
        padded.push_back(0);
        return !Decode(padded, tmp);
    }

    template <class T>
    bool Rejects(const T& m)
    {
        T back;
        return !Decode(Encode(m), back);
    }

    void TestFormats()
    {
        CHECK(IsStoryMessage(0x200) && IsStoryMessage(0x23F) && !IsStoryMessage(0x1FF) && !IsStoryMessage(0x240));
        CHECK(!sync::IsSyncMessage(0x200));

        TriggerFired t;
        t.seq = 7;
        t.room = 102;
        t.index = 2;
        t.type = 31;
        t.who = Player::Guest;
        t.cls = TriggerClass::Action;
        t.subject = 0x20000;
        TriggerFired tb;
        CHECK(RoundTrip(t, tb, 16));
        CHECK(tb.seq == 7 && tb.room == 102 && tb.index == 2 && tb.type == 31 && tb.who == Player::Guest && tb.cls == TriggerClass::Action &&
              tb.subject == 0x20000);
        {
            TriggerFired b = t;
            b.seq = 0;
            CHECK(Rejects(b));
            b = t;
            b.room = 175;
            CHECK(Rejects(b));
            b = t;
            b.room = kNoRoom;
            CHECK(Rejects(b));
            b = t;
            b.type = 45;
            CHECK(Rejects(b));
            b = t;
            b.cls = TriggerClass::Local; // never sent
            CHECK(Rejects(b));
            b = t;
            b.who = static_cast<Player>(2);
            CHECK(Rejects(b));
        }

        EventStart e;
        e.serial = 3;
        e.proposal = 9;
        e.kind = EventKind::Movie;
        e.proposer = Player::Guest;
        e.room = 156;
        e.id = 31;
        e.scriptPos = 0x1234;
        e.triggerRoom = 156;
        e.triggerIndex = 4;
        e.pos[0] = 1.5f;
        e.pos[1] = -2;
        e.pos[2] = 3;
        e.yaw = 0.25f;
        EventStart eb;
        CHECK(RoundTrip(e, eb, 40));
        CHECK(eb.serial == 3 && eb.proposal == 9 && eb.kind == EventKind::Movie && eb.proposer == Player::Guest && eb.room == 156 && eb.id == 31 &&
              eb.scriptPos == 0x1234 && eb.triggerRoom == 156 && eb.triggerIndex == 4 && eb.pos[0] == 1.5f && eb.pos[1] == -2 && eb.yaw == 0.25f);
        {
            EventStart b = e;
            b.proposal = 0;
            CHECK(Rejects(b));
            b = e;
            b.kind = static_cast<EventKind>(5);
            CHECK(Rejects(b));
            b = e;
            b.pos[1] = std::numeric_limits<float>::quiet_NaN();
            CHECK(Rejects(b));
            b = e;
            b.yaw = std::numeric_limits<float>::infinity();
            CHECK(Rejects(b));
            b = e;
            b.triggerRoom = 200;
            CHECK(Rejects(b));
            b = e;
            b.serial = 0; // a guest proposal is fine
            EventStart ok;
            CHECK(Decode(Encode(b), ok) && ok.serial == 0);
        }

        EventReady r{5, Player::Guest, ReadyMode::Direct, 15};
        EventReady rb;
        CHECK(RoundTrip(r, rb, 8));
        CHECK(rb.serial == 5 && rb.who == Player::Guest && rb.mode == ReadyMode::Direct && rb.room == 15);
        CHECK(Rejects(EventReady{0, Player::Guest, ReadyMode::Script, 15}));
        CHECK(Rejects(EventReady{5, Player::Guest, static_cast<ReadyMode>(3), 15}));

        EventDone d{5, Player::Guest, true};
        EventDone db;
        CHECK(RoundTrip(d, db, 8));
        CHECK(db.serial == 5 && db.skipped);
        CHECK(Rejects(EventDone{0, Player::Guest, false}));

        SkipVote v{5, Player::Host, true};
        SkipVote vb;
        CHECK(RoundTrip(v, vb, 8));
        CHECK(vb.serial == 5 && vb.who == Player::Host && vb.skip);
        CHECK(Rejects(SkipVote{0, Player::Host, true}));

        PullRequest p;
        p.serial = 5;
        p.room = 65;
        p.entry = 2;
        p.reason = PullReason::Split;
        p.pos[2] = 4;
        p.yaw = 1;
        PullRequest pb;
        CHECK(RoundTrip(p, pb, 24));
        CHECK(pb.serial == 5 && pb.room == 65 && pb.entry == 2 && pb.reason == PullReason::Split && pb.pos[2] == 4 && pb.yaw == 1);
        {
            PullRequest b = p;
            b.room = kNoRoom;
            CHECK(Rejects(b));
            b = p;
            b.reason = static_cast<PullReason>(0);
            CHECK(Rejects(b));
            b = p;
            b.pos[0] = std::numeric_limits<float>::quiet_NaN();
            CHECK(Rejects(b));
        }

        EventRelease rel{5, ReleasePhase::Skip, true};
        EventRelease relb;
        CHECK(RoundTrip(rel, relb, 8));
        CHECK(relb.serial == 5 && relb.phase == ReleasePhase::Skip && relb.timedOut);
        CHECK(Rejects(EventRelease{5, static_cast<ReleasePhase>(5), false}));
        CHECK(Rejects(EventRelease{0, ReleasePhase::Start, false}));

        SplitDirective s;
        s.seq = 2;
        s.split = SplitId::CableCar;
        s.op = SplitOp::SubDelete;
        s.room = 102;
        s.trigger = 2;
        s.action = CoopAction::SpectateBegin;
        s.rebecca = Role::Play;
        s.billy = Role::Spectate;
        s.phase = DirectivePhase::Apply;
        s.endsAt = SplitId::PlantReunion;
        SplitDirective sb;
        CHECK(RoundTrip(s, sb, 16));
        CHECK(sb.seq == 2 && sb.split == SplitId::CableCar && sb.op == SplitOp::SubDelete && sb.room == 102 && sb.trigger == 2 &&
              sb.action == CoopAction::SpectateBegin && sb.rebecca == Role::Play && sb.billy == Role::Spectate && sb.endsAt == SplitId::PlantReunion);
        {
            SplitDirective b = s;
            b.split = static_cast<SplitId>(12);
            CHECK(Rejects(b));
            b = s;
            b.op = static_cast<SplitOp>(15);
            CHECK(Rejects(b));
            b = s;
            b.billy = static_cast<Role>(4);
            CHECK(Rejects(b));
            b = s;
            b.action = static_cast<CoopAction>(10);
            CHECK(Rejects(b));
            b = s;
            b.phase = static_cast<DirectivePhase>(0);
            CHECK(Rejects(b));
            b = s;
            b.room = kNoRoom; // a State directive
            SplitDirective ok;
            CHECK(Decode(Encode(b), ok));
        }
    }

    // ---- Simulated link ---------------------------------------------------------------------------

    struct InFlight
    {
        uint32_t at;
        sync::OutMessage msg;
    };

    // One PC: a StorySync plus what the glue would do.
    // `now` is at or past `at` on the 32-bit clock (wraps like the game's).
    bool Reached(uint32_t now, uint32_t at) { return static_cast<int32_t>(now - at) >= 0; }

    struct Peer
    {
        explicit Peer(Player p, uint8_t character, BarrierConfig barrier = {}) : self(p), story(MakeConfig(p, character, barrier)) {}

        static StoryConfig MakeConfig(Player p, uint8_t character, BarrierConfig barrier)
        {
            StoryConfig c;
            c.self = p;
            c.localCharacter = character;
            c.barrier = barrier;
            return c;
        }

        Player self;
        StorySync story;
        Outbox out;
        StoryApply apply;
        std::vector<InFlight> inbox;

        // Glue-side state.
        uint16_t room = kNoRoom;
        uint16_t pendingWarp = kNoRoom;
        uint32_t warpDoneAt = 0;
        std::vector<TriggerFired> replays;
        int replayRuns = 0;
        std::vector<EventRelease> releases;
        std::vector<EventStart> directs;
        std::vector<PullRequest> pulls;
        std::vector<SplitDirective> directives;
        std::vector<StoryApply::DoorHeard> doors;
        uint32_t lastStartRelease = 0;
        uint32_t lastEndRelease = 0;
    };

    struct Link
    {
        Peer& host;
        Peer& guest;
        uint32_t latencyMs = 40;
        uint32_t now = 1000;
        uint32_t loadMs = 1500; // a warp takes this long
        bool up = true;

        void Connect()
        {
            host.story.SetConnected(true, host.out, host.apply);
            guest.story.SetConnected(true, guest.out, guest.apply);
            Flush();
        }

        void SetRoom(Peer& p, uint16_t room)
        {
            p.room = room;
            host.story.SetRoom(p.self, room, now);
            guest.story.SetRoom(p.self, room, now);
        }

        void Flush()
        {
            for (Peer* p : {&host, &guest})
            {
                Peer& to = p == &host ? guest : host;
                for (sync::OutMessage& m : p->out)
                    if (up)
                        to.inbox.push_back({now + latencyMs, std::move(m)});
                p->out.clear();
            }
        }

        void Collect(Peer& p)
        {
            for (const TriggerFired& t : p.apply.replays)
            {
                p.replays.push_back(t);
                // The glue calls 0x57F800 through the hook: it runs once and sends nothing.
                size_t before = p.out.size();
                if (p.story.Triggers().OnLocalTrigger(t.room, t.index, t.type, t.subject, now, p.out) == TriggerDecision::RunLocal && p.out.size() == before)
                    p.replayRuns++;
            }
            for (const EventRelease& r : p.apply.releases)
            {
                p.releases.push_back(r);
                if (r.phase == ReleasePhase::Start)
                    p.lastStartRelease = now;
                if (r.phase == ReleasePhase::End)
                    p.lastEndRelease = now;
            }
            for (const EventStart& e : p.apply.playDirect)
                p.directs.push_back(e);
            for (const PullRequest& r : p.apply.pulls)
            {
                p.pulls.push_back(r);
                p.pendingWarp = r.room;
                p.warpDoneAt = now + loadMs;
            }
            for (const SplitDirective& d : p.apply.directives)
                p.directives.push_back(d);
            for (const auto& d : p.apply.doors)
                p.doors.push_back(d);
            p.apply.Clear();
        }

        // One frame on both PCs.
        void Step(uint32_t dt = 16)
        {
            now += dt;
            for (Peer* p : {&host, &guest})
            {
                if (p->pendingWarp != kNoRoom && Reached(now, p->warpDoneAt))
                {
                    uint16_t r = p->pendingWarp;
                    p->pendingWarp = kNoRoom;
                    SetRoom(*p, r);
                }
                std::vector<InFlight> later;
                for (InFlight& f : p->inbox)
                {
                    if (Reached(now, f.at))
                        p->story.OnMessage(f.msg.type, f.msg.payload.data(), f.msg.payload.size(), now, p->out, p->apply);
                    else
                        later.push_back(std::move(f));
                }
                p->inbox.swap(later);
                p->story.Update(now, p->out, p->apply);
                Collect(*p);
            }
            Flush();
        }

        void Run(uint32_t ms)
        {
            uint32_t start = now; // elapsed, so a run may cross the 32-bit clock's wrap
            while (now - start < ms)
                Step();
        }

        void Disconnect()
        {
            up = false;
            host.inbox.clear();
            guest.inbox.clear();
            host.story.SetConnected(false, host.out, host.apply);
            guest.story.SetConnected(false, guest.out, guest.apply);
            Collect(host);
            Collect(guest);
        }
    };

    // ---- Trigger authority ------------------------------------------------------------------------

    void TestClassify()
    {
        for (int t : {1, 2, 8, 30, 31})
            CHECK(ClassifyTrigger(static_cast<uint8_t>(t), 0) == TriggerClass::Action);
        for (int t : {18, 35, 36})
            CHECK(ClassifyTrigger(static_cast<uint8_t>(t), 0) == TriggerClass::Local);
        CHECK(ClassifyTrigger(12, 0) == TriggerClass::RoomAuto); // an enemy record is dead: shared
        CHECK(ClassifyTrigger(6, 0) == TriggerClass::PlayerAuto);
        CHECK(ClassifyTrigger(4, kSubjectControlled) == TriggerClass::PlayerAuto);
        CHECK(ClassifyTrigger(5, kSubjectControlled | 3) == TriggerClass::PlayerAuto);
        CHECK(ClassifyTrigger(4, kSubjectPartner) == TriggerClass::RoomAuto);
        CHECK(ClassifyTrigger(4, kSubjectAnyChara) == TriggerClass::RoomAuto);
        for (int t : {10, 11, 14, 15, 17, 25, 26, 27, 34, 37, 40, 44})
            CHECK(ClassifyTrigger(static_cast<uint8_t>(t), 0) == TriggerClass::RoomAuto);
    }

    // Fires a trigger on a peer the way the hook would, and replays what arrives.
    struct TriggerRun
    {
        int runs = 0;
    };

    void TestTriggers()
    {
        Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
        Link link{host, guest};

        // Not connected: everything runs locally, nothing is sent.
        CHECK(host.story.Triggers().OnLocalTrigger(50, 1, 31, 0, link.now, host.out) == TriggerDecision::RunLocal);
        CHECK(host.out.empty());

        link.Connect();
        link.SetRoom(host, 50);
        link.SetRoom(guest, 50);

        // Local types: both run their own, nothing sent.
        CHECK(host.story.Triggers().OnLocalTrigger(50, 0, 18, 0, link.now, host.out) == TriggerDecision::RunLocal);
        CHECK(guest.story.Triggers().OnLocalTrigger(50, 0, 18, 0, link.now, guest.out) == TriggerDecision::RunLocal);
        CHECK(guest.story.Triggers().OnLocalTrigger(50, 3, 35, 0, link.now, guest.out) == TriggerDecision::RunLocal);
        CHECK(host.out.empty() && guest.out.empty());

        // Action by the guest in the shared room: runs there, the host replays it once.
        CHECK(guest.story.Triggers().OnLocalTrigger(50, 10, 1, 0, link.now, guest.out) == TriggerDecision::RunAndBroadcast);
        CHECK(guest.out.size() == 1);
        link.Run(100);
        CHECK(host.replays.size() == 1 && host.replays[0].room == 50 && host.replays[0].index == 10 && host.replays[0].who == Player::Guest);
        CHECK(host.replayRuns == 1); // through the hook: ran once, sent nothing
        // The host's own scanner seeing it again within the window: suppressed (it is the guest's run).
        CHECK(host.story.Triggers().OnLocalTrigger(50, 10, 1, 0, link.now, host.out) == TriggerDecision::Suppress);
        link.Run(1100);
        // After the window it is a new press.
        CHECK(host.story.Triggers().OnLocalTrigger(50, 10, 1, 0, link.now, host.out) == TriggerDecision::RunAndBroadcast);
        link.Run(100);
        CHECK(guest.replays.size() == 1 && guest.replayRuns == 1);
        link.Run(1100);

        // Automatic in the shared room: the host (owner) runs and broadcasts, the guest suppresses
        // its own and replays the host's.
        host.replays.clear();
        guest.replays.clear();
        CHECK(guest.story.Triggers().OnLocalTrigger(50, 5, 11, 0, link.now, guest.out) == TriggerDecision::Suppress);
        CHECK(guest.story.Triggers().OnLocalTrigger(50, 6, 4, kSubjectPartner, link.now, guest.out) == TriggerDecision::Suppress);
        CHECK(host.story.Triggers().OnLocalTrigger(50, 5, 11, 0, link.now, host.out) == TriggerDecision::RunAndBroadcast);
        link.Run(100);
        CHECK(guest.replays.size() == 1 && guest.replays[0].index == 5 && guest.replays[0].cls == TriggerClass::RoomAuto);
        CHECK(guest.replayRuns == 2);
        // The guest's scanner still sees the condition: suppressed (the host owns the room).
        CHECK(guest.story.Triggers().OnLocalTrigger(50, 5, 11, 0, link.now, guest.out) == TriggerDecision::Suppress);
        // An armed replay the glue never runs through the hook expires after a frame.
        {
            TriggerConfig cfg;
            cfg.self = Player::Guest;
            TriggerAuthority ta(cfg);
            ta.SetConnected(true);
            ta.SetRoom(Player::Guest, 50);
            TriggerFired f;
            f.seq = 1;
            f.room = 50;
            f.index = 1;
            f.type = 1;
            f.cls = TriggerClass::Action;
            CHECK(ta.OnRemoteTrigger(f, 0) == RemoteTriggerResult::Replay);
            uint32_t t = RunFrames(ta, 0, 2000);
            Outbox o;
            CHECK(ta.OnLocalTrigger(50, 2, 1, 0, t, o) == TriggerDecision::RunAndBroadcast);
            CHECK(ta.OnLocalTrigger(50, 1, 1, 0, t, o) == TriggerDecision::RunAndBroadcast); // not taken as the replay
        }
        link.Run(1100);

        // The guest alone in its room owns it: its automatic triggers run there; the host, elsewhere,
        // doesn't replay (state sync carries the effects).
        link.SetRoom(guest, 60);
        host.replays.clear();
        guest.replays.clear();
        CHECK(guest.story.Triggers().OnLocalTrigger(60, 2, 25, 0, link.now, guest.out) == TriggerDecision::RunAndBroadcast);
        CHECK(host.story.Triggers().OnLocalTrigger(50, 2, 25, 0, link.now, host.out) == TriggerDecision::RunAndBroadcast);
        link.Run(100);
        CHECK(host.replays.empty());
        CHECK(guest.replays.empty()); // room 50 isn't the guest's
        CHECK(host.story.Triggers().Stats().ignored >= 1 && guest.story.Triggers().Stats().ignored >= 1);
        link.Run(1100);

        // Both PCs fire the same PlayerAuto trigger in the same frame (each player walked into the
        // zone): each runs it once, neither replays the other's.
        link.SetRoom(guest, 50);
        host.replays.clear();
        guest.replays.clear();
        CHECK(host.story.Triggers().OnLocalTrigger(50, 7, 4, kSubjectControlled, link.now, host.out) == TriggerDecision::RunAndBroadcast);
        CHECK(guest.story.Triggers().OnLocalTrigger(50, 7, 4, kSubjectControlled, link.now, guest.out) == TriggerDecision::RunAndBroadcast);
        link.Run(100);
        CHECK(host.replays.empty() && guest.replays.empty());
        link.Run(1100);

        // Ownership race: both believe they own a room (stale rooms) and fire the same automatic
        // trigger: one run each, no replays.
        CHECK(host.story.Triggers().OnLocalTrigger(50, 8, 14, 0, link.now, host.out) == TriggerDecision::RunAndBroadcast);
        TriggerFired fake;
        fake.seq = 1000;
        fake.room = 50;
        fake.index = 8;
        fake.type = 14;
        fake.who = Player::Guest;
        CHECK(host.story.Triggers().OnRemoteTrigger(fake, link.now) == RemoteTriggerResult::AlreadyRan);
        // A repeated seq is a duplicate.
        CHECK(host.story.Triggers().OnRemoteTrigger(fake, link.now) == RemoteTriggerResult::Duplicate);
        link.Run(1100);

        // Overrides: a per-trigger class wins over the type table.
        {
            TriggerConfig cfg;
            cfg.self = Player::Guest;
            cfg.overrides.push_back({50, 9, TriggerClass::Local});
            TriggerAuthority ta(cfg);
            ta.SetConnected(true);
            ta.SetRoom(Player::Host, 50);
            ta.SetRoom(Player::Guest, 50);
            Outbox o;
            CHECK(ta.OnLocalTrigger(50, 9, 11, 0, 0, o) == TriggerDecision::RunLocal);
            CHECK(ta.OnLocalTrigger(50, 8, 11, 0, 0, o) == TriggerDecision::Suppress);
            CHECK(o.empty());
        }

        // Disconnect: no more suppression, sequences restart.
        link.Disconnect();
        CHECK(guest.story.Triggers().OnLocalTrigger(50, 5, 11, 0, link.now, guest.out) == TriggerDecision::RunLocal);
        TriggerFired again = fake;
        again.seq = 1;
        CHECK(host.story.Triggers().OnRemoteTrigger(again, link.now) == RemoteTriggerResult::Disconnected);
    }

    // ---- Event barrier ----------------------------------------------------------------------------

    LocalOp Demo(uint16_t room, uint32_t id, uint32_t pos = 0x40, uint8_t trigger = 4)
    {
        LocalOp op;
        op.kind = EventKind::Demo;
        op.id = id;
        op.room = room;
        op.scriptPos = pos;
        op.triggerRoom = room;
        op.triggerIndex = trigger;
        op.pos[0] = 10;
        op.yaw = 1;
        return op;
    }

    // A script held at an event op, as the glue drives it: calls OnLocalOp every frame while step 0,
    // then plays for `playMs`, then calls OnLocalEnd until free.
    struct ScriptSim
    {
        Peer* peer = nullptr;
        LocalOp op;
        bool active = false;
        bool playing = false;
        bool waitingEnd = false;
        bool done = false;
        bool skippedOp = false;
        uint32_t playMs = 3000;
        uint32_t playUntil = 0;
        uint32_t ranAt = 0;
        uint32_t holdFrames = 0;

        void Start(Peer& p, const LocalOp& o)
        {
            peer = &p;
            op = o;
            active = true;
        }

        void Frame(uint32_t now)
        {
            if (!active || done)
                return;
            if (!playing && !waitingEnd)
            {
                OpDecision d = peer->story.Barrier().OnLocalOp(op, now, peer->out);
                if (d == OpDecision::Hold)
                {
                    holdFrames++;
                    return;
                }
                if (d == OpDecision::SkipOp)
                {
                    skippedOp = true;
                    done = true;
                    return;
                }
                playing = true;
                ranAt = now;
                playUntil = now + playMs;
                return;
            }
            if (playing)
            {
                bool skip = std::any_of(peer->releases.begin(), peer->releases.end(), [](const EventRelease& r) { return r.phase == ReleasePhase::Skip; });
                if (!Reached(now, playUntil) && !skip)
                    return;
                playing = false;
                waitingEnd = true;
            }
            if (waitingEnd && !peer->story.Barrier().OnLocalEnd(now, peer->out))
            {
                waitingEnd = false;
                done = true;
            }
        }
    };

    // The glue's direct playback (released, no local script at the op).
    struct DirectSim
    {
        Peer* peer = nullptr;
        size_t seen = 0;
        bool playing = false;
        bool waitingEnd = false;
        uint32_t playUntil = 0;
        uint32_t playMs = 3000;
        int plays = 0;

        void Frame(uint32_t now)
        {
            if (peer->directs.size() > seen)
            {
                seen = peer->directs.size();
                playing = true;
                plays++;
                playUntil = now + playMs;
            }
            if (playing)
            {
                bool skip = std::any_of(peer->releases.begin(), peer->releases.end(), [](const EventRelease& r) { return r.phase == ReleasePhase::Skip; });
                if (!Reached(now, playUntil) && !skip)
                    return;
                playing = false;
                waitingEnd = true;
            }
            if (waitingEnd && !peer->story.Barrier().OnLocalEnd(now, peer->out))
                waitingEnd = false;
        }
    };

    struct Scene
    {
        Peer host{Player::Host, kRebecca, Cfg()};
        Peer guest{Player::Guest, kBilly, Cfg()};
        Link link{host, guest};
        ScriptSim hs, gs;
        DirectSim hd, gd;

        static BarrierConfig Cfg()
        {
            BarrierConfig c;
            c.startTimeoutMs = 10000;
            c.endTimeoutMs = 8000;
            c.skipTimeoutMs = 4000;
            return c;
        }

        Scene()
        {
            hd.peer = &host;
            gd.peer = &guest;
            link.Connect();
        }

        void Run(uint32_t ms)
        {
            uint32_t start = link.now;
            while (link.now - start < ms)
            {
                link.Step();
                hs.Frame(link.now);
                gs.Frame(link.now);
                hd.Frame(link.now);
                gd.Frame(link.now);
                link.Flush();
            }
        }

        // Both PCs take roles in which `character` spectates (from the story flags, as after a load):
        // Billy before the join (flag 99 clear), Rebecca caged in sh1d (flags 99 and 178).
        void Spectating(uint8_t character)
        {
            auto flags = [character](uint16_t id) { return character == kRebecca && (id == flags::kPartnerJoined || id == flags::kCaged); };
            host.story.Splits().FromFlags(flags);
            guest.story.Splits().FromFlags(flags);
            Run(16); // StorySync::Update hands the roles to the barrier
        }

        bool Released(Peer& p, ReleasePhase phase) const
        {
            // A plain loop: i686 MinGW GCC 14 at -O3 -fno-strict-aliasing (the Dockerfile's build) got
            // std::any_of with a by-reference capture of `phase` wrong here once inlined (TestBarrierSkip,
            // TestBarrierDisconnect failed; MSVC, GCC 13 and x86-64 GCC 14 with ASan/UBSan passed).
            for (const EventRelease& r : p.releases)
                if (r.phase == phase)
                    return true;
            return false;
        }
    };

    void TestBarrierBothInRoom()
    {
        Scene s;
        s.link.SetRoom(s.host, 15);
        s.link.SetRoom(s.guest, 15);
        // The host's script reaches Demo_Start 26; the guest's replayed copy 200 ms later.
        s.hs.Start(s.host, Demo(15, 26));
        s.Run(50);
        CHECK(s.host.story.Barrier().ShouldHold());
        CHECK(s.hs.holdFrames > 0 && !s.hs.playing);
        CHECK(s.guest.story.Barrier().Stage() == BarrierStage::WaitStart);
        s.Run(150);
        s.gs.Start(s.guest, Demo(15, 26));
        s.Run(200);
        // Both scripts ran the op, released by the same EventRelease.
        CHECK(s.hs.playing && s.gs.playing);
        CHECK(s.host.directs.empty() && s.guest.directs.empty());
        CHECK(s.guest.lastStartRelease - s.host.lastStartRelease >= s.link.latencyMs);
        CHECK(s.guest.lastStartRelease - s.host.lastStartRelease < s.link.latencyMs + 32); // one frame of rounding
        // The host finishes first and waits for the guest.
        s.gs.playMs = 0;
        s.gs.playUntil += 500;
        s.Run(3000);
        CHECK(s.hs.waitingEnd && !s.hs.done);
        CHECK(s.host.story.Barrier().ShouldHold());
        s.Run(1000);
        CHECK(s.hs.done && s.gs.done);
        CHECK(!s.host.story.Barrier().ShouldHold() && !s.guest.story.Barrier().ShouldHold());
        CHECK(s.Released(s.host, ReleasePhase::End) && s.Released(s.guest, ReleasePhase::End));
        CHECK(s.host.story.Barrier().Stats().startTimeouts == 0 && s.host.story.Barrier().Stats().endTimeouts == 0);
        CHECK(s.host.pulls.empty() && s.guest.pulls.empty());

        // The same op reached again (a slow copy of the script): already shown -> SkipOp.
        OpDecision again = s.guest.story.Barrier().OnLocalOp(Demo(15, 26), s.link.now, s.guest.out);
        CHECK(again == OpDecision::SkipOp);
        // EventExec is never held and sends nothing.
        LocalOp exec = Demo(15, 3);
        exec.kind = EventKind::EventExec;
        CHECK(s.host.story.Barrier().OnLocalOp(exec, s.link.now, s.host.out) == OpDecision::Run);
        CHECK(s.host.out.empty());
    }

    // Review ST2: the host's script thread stopped during the event (a room change, a game over) or the game's event skip
    // ran its op past the hook's end check: OnLocalEnd never came, and the host's barrier stayed in Playing for good.
    // The glue's EventEndWatch sees the thread gone and ends the event here.
    void TestBarrierEndWatch()
    {
        int thread = 0;
        const uint8_t scriptA[4] = {}, scriptB[4] = {};
        EventEndWatch w;
        CHECK(!w.Watching() && !w.Ended(false, nullptr, 0));
        w.Start(&thread, scriptA, 0x40, 7);
        CHECK(w.Watching() && w.serial == 7);
        CHECK(!w.Ended(true, scriptA, 0x40));  // still at the op
        CHECK(w.Ended(false, scriptA, 0x40));  // the thread was freed
        CHECK(w.Ended(true, scriptB, 0x40));   // the thread runs another script
        CHECK(w.Ended(true, scriptA, 0x44));   // its pc left the op
        w.Clear();
        CHECK(!w.Watching());

        Scene s;
        s.link.SetRoom(s.host, 15);
        s.link.SetRoom(s.guest, 15);
        s.hs.Start(s.host, Demo(15, 26));
        s.gs.Start(s.guest, Demo(15, 26));
        s.Run(500);
        CHECK(s.hs.playing && s.gs.playing);
        CHECK(s.host.story.Barrier().Stage() == BarrierStage::Playing);
        w.Start(&thread, scriptA, 0x40, s.host.story.Barrier().Serial());
        // The host's thread stops: its script never reports the end. The guest finishes; the host stays in Playing.
        s.hs.active = false;
        s.Run(30000);
        CHECK(s.gs.waitingEnd && !s.gs.done); // the guest waits at its end barrier: the host never releases it
        CHECK(s.host.story.Barrier().Stage() == BarrierStage::Playing);
        CHECK(!s.Released(s.host, ReleasePhase::End));
        // The watch: the thread is gone, the barrier is on the same event -> OnLocalEnd; the guest's done is in: released.
        CHECK(w.Ended(false, scriptA, 0x40) && w.serial == s.host.story.Barrier().Serial());
        s.host.story.Barrier().OnLocalEnd(s.link.now, s.host.out);
        s.Run(200);
        CHECK(s.host.story.Barrier().Stage() == BarrierStage::Idle && s.guest.story.Barrier().Stage() == BarrierStage::Idle);
        CHECK(s.Released(s.host, ReleasePhase::End) && s.Released(s.guest, ReleasePhase::End));
        CHECK(!s.host.story.Barrier().ShouldHold() && !s.guest.story.Barrier().ShouldHold());
        CHECK(s.gs.done && s.host.story.Barrier().Stats().endTimeouts == 0);
    }

    void TestBarrierCharacterBranches()
    {
        // ch03 T6 branches by character: the host's script reaches Demo 82 (Rebecca) at 0x48C, the
        // guest's Demo 81 (Billy) at 0x49E. Same trigger, first event op of the run: one event, each
        // PC plays its own op, nobody plays directly.
        Scene s;
        s.link.SetRoom(s.host, 102);
        s.link.SetRoom(s.guest, 102);
        LocalOp h = Demo(102, 82, 0x48C, 6);
        LocalOp g = Demo(102, 81, 0x49E, 6);
        h.ordinal = g.ordinal = 1;
        s.hs.Start(s.host, h);
        s.Run(100);
        s.gs.Start(s.guest, g);
        s.Run(500);
        CHECK(s.hs.playing && s.gs.playing);
        CHECK(s.host.story.Barrier().Stats().events == 1 && s.guest.story.Barrier().Stats().events == 1);
        CHECK(s.host.directs.empty() && s.guest.directs.empty());
        s.Run(4000);
        CHECK(s.hs.done && s.gs.done);
        // The next event op of the same run (ordinal 2) is a new event, not "already shown".
        LocalOp next = Demo(102, 83, 0x4B0, 6);
        next.ordinal = 2;
        CHECK(s.host.story.Barrier().OnLocalOp(next, s.link.now, s.host.out) == OpDecision::Hold);
    }

    void TestBarrierCrossingProposals()
    {
        // Both scripts reach the same op in the same frame (the guest's proposal crosses the host's
        // event): one event, both run the op.
        Scene s;
        s.link.SetRoom(s.host, 65);
        s.link.SetRoom(s.guest, 65);
        s.hs.Start(s.host, Demo(65, 51));
        s.gs.Start(s.guest, Demo(65, 51));
        s.Run(500);
        CHECK(s.hs.playing && s.gs.playing);
        CHECK(s.host.story.Barrier().Stats().events == 1 && s.guest.story.Barrier().Stats().events == 1);
        CHECK(s.host.directs.empty() && s.guest.directs.empty());
        s.Run(4000);
        CHECK(s.hs.done && s.gs.done);
    }

    void TestBarrierPull()
    {
        // The guest spectates elsewhere: the host's demo pulls it in, waits for it to load, then the
        // guest plays the demo directly (no script there).
        Scene s;
        s.Spectating(kBilly);
        s.link.SetRoom(s.host, 0);
        s.link.SetRoom(s.guest, 10);
        s.hs.Start(s.host, Demo(0, 7));
        s.Run(200);
        CHECK(s.guest.pulls.size() == 1 && s.guest.pulls[0].room == 0 && s.guest.pulls[0].reason == PullReason::Event && s.guest.pulls[0].pos[0] == 10);
        CHECK(s.host.story.Barrier().ShouldHold() && !s.hs.playing);
        s.Run(1500); // loading
        CHECK(s.guest.room == 0);
        CHECK(!s.hs.playing);
        s.Run(800); // direct grace
        CHECK(s.hs.playing);
        CHECK(s.guest.directs.size() == 1 && s.guest.directs[0].id == 7);
        CHECK(s.gd.plays == 1);
        s.Run(4000);
        CHECK(s.hs.done && !s.gd.playing && !s.gd.waitingEnd);
        CHECK(!s.guest.story.Barrier().ShouldHold());
        // The guest's own script reaching the same op later: already shown.
        CHECK(s.guest.story.Barrier().OnLocalOp(Demo(0, 7), s.link.now, s.guest.out) == OpDecision::SkipOp);
    }

    // M15: a playing player in another room isn't pulled into an event (tr11 T3's Movie 10 pulled the
    // guest from tr22 onto the host's spot on the roof, and the host waited while the guest was in
    // its pause menu). The event plays on the PC in its room at once; the other one isn't held.
    // A cutscene only one player watches: that player's Esc skips it at once (no vote, no 5 s). The other
    // PC presses nothing. A cutscene both watch still needs both votes (or the host's after the timeout).
    void TestBarrierSoloSkip()
    {
        // The guest's own event while the host plays in another room (tr0b's Movie 11, the host in tr11).
        {
            Scene s;
            s.link.SetRoom(s.host, 0x11);
            s.link.SetRoom(s.guest, 0x0B);
            s.gs.playMs = 30000;
            LocalOp movie = Demo(0x0B, 11);
            movie.kind = EventKind::Movie;
            s.gs.Start(s.guest, movie);
            s.Run(300);
            CHECK(s.gs.playing && !s.hs.active);
            auto& hb = s.host.story.Barrier();
            auto& gb = s.guest.story.Barrier();
            CHECK(!hb.Watches(Player::Host) && hb.Watches(Player::Guest));
            CHECK(gb.Watches(Player::Guest) && !gb.Watches(Player::Host));
            gb.VoteSkip(true, s.link.now, s.guest.out);
            s.Run(200);
            CHECK(s.Released(s.guest, ReleasePhase::Skip) && !s.Released(s.host, ReleasePhase::Skip));
            CHECK(hb.Stats().skips == 1 && hb.Stats().soloSkips == 1);
            s.Run(300);
            CHECK(s.gs.done && !hb.Active() && !gb.Active());
        }
        // The host's own event while the guest plays elsewhere: the host's Esc skips at once.
        {
            Scene s;
            s.link.SetRoom(s.host, 17);
            s.link.SetRoom(s.guest, 34);
            s.hs.playMs = 30000;
            LocalOp movie = Demo(17, 10);
            movie.kind = EventKind::Movie;
            s.hs.Start(s.host, movie);
            s.Run(300);
            CHECK(s.hs.playing);
            CHECK(s.host.story.Barrier().Watches(Player::Host) && !s.host.story.Barrier().Watches(Player::Guest));
            s.host.story.Barrier().VoteSkip(true, s.link.now, s.host.out);
            s.Run(200);
            CHECK(s.Released(s.host, ReleasePhase::Skip) && !s.Released(s.guest, ReleasePhase::Skip));
            s.Run(300);
            CHECK(s.hs.done && s.host.story.Barrier().Stats().soloSkips == 1);
        }
        // Both watch, the host finishes first (its end barrier waits): the guest now watches alone.
        {
            Scene s;
            s.link.SetRoom(s.host, 15);
            s.link.SetRoom(s.guest, 15);
            s.hs.playMs = 2000;
            s.gs.playMs = 30000;
            s.hs.Start(s.host, Demo(15, 26));
            s.gs.Start(s.guest, Demo(15, 26));
            s.Run(300);
            CHECK(s.hs.playing && s.gs.playing);
            CHECK(s.host.story.Barrier().Watches(Player::Host) && s.host.story.Barrier().Watches(Player::Guest));
            s.guest.story.Barrier().VoteSkip(true, s.link.now, s.guest.out);
            s.Run(1000);
            CHECK(!s.Released(s.guest, ReleasePhase::Skip)); // the host still watches: a vote
            s.Run(1500); // the host finished at 2.0 s: its Watches is false, the guest's vote passes
            CHECK(s.Released(s.guest, ReleasePhase::Skip) && !s.Released(s.host, ReleasePhase::Skip));
            s.Run(500);
            CHECK(s.hs.done && s.gs.done && s.host.story.Barrier().Stats().soloSkips == 1);
        }
        // Both watch: the guest's vote alone skips nothing; the host's alone only after skipTimeoutMs.
        {
            Scene s;
            s.link.SetRoom(s.host, 15);
            s.link.SetRoom(s.guest, 15);
            s.hs.playMs = s.gs.playMs = 30000;
            s.hs.Start(s.host, Demo(15, 26));
            s.gs.Start(s.guest, Demo(15, 26));
            s.Run(300);
            CHECK(s.guest.story.Barrier().Watches(Player::Host) && s.guest.story.Barrier().Watches(Player::Guest));
            s.guest.story.Barrier().VoteSkip(true, s.link.now, s.guest.out);
            s.Run(6000);
            CHECK(!s.Released(s.host, ReleasePhase::Skip) && !s.Released(s.guest, ReleasePhase::Skip));
            s.guest.story.Barrier().VoteSkip(false, s.link.now, s.guest.out);
            s.Run(200);
            s.host.story.Barrier().VoteSkip(true, s.link.now, s.host.out);
            s.Run(2000);
            CHECK(!s.Released(s.host, ReleasePhase::Skip));
            s.Run(2500);
            CHECK(s.Released(s.host, ReleasePhase::Skip) && s.Released(s.guest, ReleasePhase::Skip));
            CHECK(s.host.story.Barrier().Stats().soloSkips == 0);
        }
    }

    void TestBarrierPlayingElsewhere()
    {
        {
            Scene s;
            s.link.SetRoom(s.host, 17);
            s.link.SetRoom(s.guest, 34);
            LocalOp movie = Demo(17, 10);
            movie.kind = EventKind::Movie;
            s.hs.Start(s.host, movie);
            s.Run(100);
            CHECK(s.hs.playing);
            CHECK(s.guest.pulls.empty() && s.host.pulls.empty());
            CHECK(s.host.story.Barrier().Stats().pulls == 0 && s.host.story.Barrier().Stats().startTimeouts == 0);
            CHECK(!s.guest.story.Barrier().ShouldHold());
            CHECK(s.guest.directs.empty() && s.gd.plays == 0);
            s.Run(4000);
            CHECK(s.hs.done);
            CHECK(!s.host.story.Barrier().ShouldHold() && !s.guest.story.Barrier().ShouldHold());
            CHECK(s.guest.room == 34); // stayed where it was
            CHECK(s.host.story.Barrier().Stats().endTimeouts == 0);
        }
        // The guest's own event while the host plays elsewhere: the host isn't pulled either.
        {
            Scene s;
            s.link.SetRoom(s.host, 50);
            s.link.SetRoom(s.guest, 156);
            s.gs.Start(s.guest, Demo(156, 31));
            s.Run(300);
            CHECK(s.gs.playing && s.host.pulls.empty() && s.host.directs.empty());
            s.Run(4000);
            CHECK(s.gs.done && s.host.room == 50);
        }
        // A split op (SubMove) just pulled the other player into the room: the event waits for it.
        {
            Scene s;
            s.link.SetRoom(s.host, 0);
            s.link.SetRoom(s.guest, 10);
            s.host.story.Barrier().NotePulled(Player::Guest, 0, s.link.now);
            s.hs.Start(s.host, Demo(0, 2));
            s.Run(200);
            CHECK(!s.hs.playing && s.host.story.Barrier().ShouldHold());
            CHECK(s.guest.pulls.size() == 1 && s.guest.pulls[0].reason == PullReason::Event);
            s.Run(2500);
            CHECK(s.guest.room == 0 && s.hs.playing && s.gd.plays == 1);
            s.Run(5000);
            CHECK(s.hs.done);
        }
        // ... but not a pull into another room, nor one from long ago.
        {
            Scene s;
            s.link.SetRoom(s.host, 0);
            s.link.SetRoom(s.guest, 10);
            s.host.story.Barrier().NotePulled(Player::Guest, 3, s.link.now);
            s.hs.Start(s.host, Demo(0, 2));
            s.Run(100);
            CHECK(s.hs.playing && s.guest.pulls.empty());
        }
        {
            Scene s;
            s.link.SetRoom(s.host, 0);
            s.link.SetRoom(s.guest, 10);
            s.host.story.Barrier().NotePulled(Player::Guest, 0, s.link.now);
            s.Run(16000);
            s.hs.Start(s.host, Demo(0, 2));
            s.Run(100);
            CHECK(s.hs.playing && s.guest.pulls.empty());
        }
        // A split pull that arrives as a message counts on the PC it pulls (here the host).
        {
            Scene s;
            s.link.SetRoom(s.host, 50);
            s.link.SetRoom(s.guest, 0);
            float pos[3] = {1, 2, 3};
            SplitOutcome o = s.guest.story.Splits().OnLocalOp(0, 2, SplitOp::SubMove, nullptr, pos, 0, s.guest.out);
            CHECK(o.pulled);
            s.link.Flush();
            s.Run(100);
            CHECK(s.host.pulls.size() == 1 && s.host.pulls[0].reason == PullReason::Split);
            s.gs.Start(s.guest, Demo(0, 4));
            s.Run(200);
            CHECK(!s.gs.playing); // the host is on its way
            s.Run(3000);
            CHECK(s.host.room == 0 && s.gs.playing);
        }
        // AwaitsLocal: the guest is in the event's room but not ready (in a menu, its replay can't run).
        {
            Scene s;
            s.link.SetRoom(s.host, 15);
            s.link.SetRoom(s.guest, 15);
            s.hs.Start(s.host, Demo(15, 26));
            s.Run(100);
            CHECK(s.guest.story.Barrier().AwaitsLocal() || s.guest.story.Barrier().Stage() != BarrierStage::WaitStart);
            CHECK(!s.host.story.Barrier().AwaitsLocal());
        }
    }

    // Review S11: readiness measured by elapsed times across the 32-bit clock's wrap. The event is created
    // before the wrap, the pulled host enters its room after it: ready only directGraceMs after entering.
    void TestBarrierReadyAcrossWrap()
    {
        Scene s;
        s.link.now = 0xFFFFFFFFu - 1000;
        s.Spectating(kRebecca);
        s.link.SetRoom(s.host, 50);
        s.link.SetRoom(s.guest, 156);
        LocalOp movie = Demo(156, 31);
        movie.kind = EventKind::Movie;
        s.gs.Start(s.guest, movie);
        for (int i = 0; i < 400 && s.host.room != 156; i++)
            s.Run(16);
        CHECK(s.host.room == 156 && s.link.now < 0x80000000u); // arrived after the wrap
        s.Run(200);
        CHECK(!s.gs.playing); // not ready yet: entered 200 ms ago
        s.Run(1000);
        CHECK(s.gs.playing);
    }

    void TestBarrierGuestProposal()
    {
        // The guest's script reaches a movie; the host spectates elsewhere and pulls itself in.
        Scene s;
        s.Spectating(kRebecca);
        s.link.SetRoom(s.host, 50);
        s.link.SetRoom(s.guest, 156);
        LocalOp movie = Demo(156, 31);
        movie.kind = EventKind::Movie;
        s.gs.Start(s.guest, movie);
        s.Run(200);
        CHECK(s.host.pulls.size() == 1 && s.host.pulls[0].room == 156);
        CHECK(s.guest.pulls.empty());
        CHECK(s.guest.story.Barrier().ShouldHold() && !s.gs.playing);
        s.Run(2500);
        CHECK(s.host.room == 156);
        CHECK(s.gs.playing && s.host.directs.size() == 1 && s.host.directs[0].kind == EventKind::Movie);
        s.Run(4000);
        CHECK(s.gs.done && !s.host.story.Barrier().ShouldHold() && !s.guest.story.Barrier().ShouldHold());
    }

    void TestBarrierSkip()
    {
        // Both vote: skipped at once.
        {
            Scene s;
            s.link.SetRoom(s.host, 15);
            s.link.SetRoom(s.guest, 15);
            s.hs.playMs = s.gs.playMs = 60000;
            s.hs.Start(s.host, Demo(15, 26));
            s.gs.Start(s.guest, Demo(15, 26));
            s.Run(300);
            CHECK(s.hs.playing && s.gs.playing);
            s.guest.story.Barrier().VoteSkip(true, s.link.now, s.guest.out);
            s.Run(200);
            CHECK(!s.Released(s.host, ReleasePhase::Skip));
            CHECK(!s.host.releases.empty());
            s.host.story.Barrier().VoteSkip(true, s.link.now, s.host.out);
            s.Run(200);
            CHECK(s.Released(s.host, ReleasePhase::Skip) && s.Released(s.guest, ReleasePhase::Skip));
            CHECK(s.guest.apply.peerVotes.empty()); // collected each frame; the host's vote reached the guest
            s.Run(500);
            CHECK(s.hs.done && s.gs.done);
            CHECK(s.host.story.Barrier().Stats().skips == 1);
        }
        // Only the guest votes: never forced.
        {
            Scene s;
            s.link.SetRoom(s.host, 15);
            s.link.SetRoom(s.guest, 15);
            s.hs.playMs = s.gs.playMs = 20000;
            s.hs.Start(s.host, Demo(15, 26));
            s.gs.Start(s.guest, Demo(15, 26));
            s.Run(300);
            s.guest.story.Barrier().VoteSkip(true, s.link.now, s.guest.out);
            s.Run(10000);
            CHECK(!s.Released(s.host, ReleasePhase::Skip));
            // Withdrawing and the host voting: the host decides after skipTimeoutMs.
            s.guest.story.Barrier().VoteSkip(false, s.link.now, s.guest.out);
            s.Run(200);
            s.host.story.Barrier().VoteSkip(true, s.link.now, s.host.out);
            s.Run(3000);
            CHECK(!s.Released(s.host, ReleasePhase::Skip));
            s.Run(1200);
            CHECK(s.Released(s.host, ReleasePhase::Skip) && s.Released(s.guest, ReleasePhase::Skip));
        }
        // skipTimeoutMs = 0: both must vote.
        {
            BarrierConfig c = Scene::Cfg();
            c.skipTimeoutMs = 0;
            Peer host(Player::Host, kRebecca, c), guest(Player::Guest, kBilly, c);
            Link link{host, guest};
            link.Connect();
            link.SetRoom(host, 15);
            link.SetRoom(guest, 15);
            ScriptSim hs;
            hs.playMs = 30000;
            hs.Start(host, Demo(15, 26));
            DirectSim gd;
            gd.peer = &guest;
            gd.playMs = 60000; // still watching (one who finished first no longer holds up a skip)
            for (int i = 0; i < 100; i++)
            {
                link.Step();
                hs.Frame(link.now);
                gd.Frame(link.now);
                link.Flush();
            }
            CHECK(hs.playing && gd.plays == 1);
            host.story.Barrier().VoteSkip(true, link.now, host.out);
            for (int i = 0; i < 1000; i++)
            {
                link.Step();
                hs.Frame(link.now);
                gd.Frame(link.now);
                link.Flush();
            }
            CHECK(std::none_of(host.releases.begin(), host.releases.end(), [](const EventRelease& r) { return r.phase == ReleasePhase::Skip; }));
        }
    }

    void TestBarrierTimeouts()
    {
        // Start timeout: the guest never arrives (its load hangs): the host plays alone after
        // startTimeoutMs; the guest, when it is finally there, doesn't play it.
        {
            Scene s;
            s.Spectating(kBilly);
            s.link.loadMs = 60000;
            s.link.SetRoom(s.host, 0);
            s.link.SetRoom(s.guest, 10);
            s.hs.Start(s.host, Demo(0, 7));
            s.Run(9000);
            CHECK(!s.hs.playing);
            s.Run(1500);
            CHECK(s.hs.playing);
            CHECK(s.host.story.Barrier().Stats().startTimeouts == 1);
            CHECK(!s.guest.releases.empty() && s.guest.releases[0].timedOut);
            CHECK(s.guest.directs.empty());
            s.Run(3500);
            CHECK(s.hs.done); // the guest's (skipped) EventDone came at the release
            CHECK(s.host.story.Barrier().Stats().endTimeouts == 0);
            CHECK(!s.guest.story.Barrier().ShouldHold());
        }
        // Review S2: a guest-started movie; the spectating host is pulled but never arrives (its load
        // hangs). After startTimeoutMs the guest plays it alone; the host misses it; the end follows the guest.
        {
            Scene s;
            s.Spectating(kRebecca);
            s.link.loadMs = 600000;
            s.link.SetRoom(s.host, 50);
            s.link.SetRoom(s.guest, 156);
            LocalOp movie = Demo(156, 31);
            movie.kind = EventKind::Movie;
            s.gs.Start(s.guest, movie);
            s.Run(9000);
            CHECK(!s.gs.playing && s.host.pulls.size() == 1);
            s.Run(1500);
            CHECK(s.gs.playing);
            CHECK(s.host.story.Barrier().Stats().hostStartTimeouts == 1 && s.host.story.Barrier().Stats().startTimeouts == 0);
            CHECK(s.Released(s.guest, ReleasePhase::Start) && !s.guest.releases[0].timedOut);
            s.Run(6000);
            CHECK(s.gs.done && !s.guest.story.Barrier().ShouldHold() && !s.host.story.Barrier().ShouldHold());
        }
        // End timeout: the guest never reports its end.
        {
            Scene s;
            s.link.SetRoom(s.host, 15);
            s.link.SetRoom(s.guest, 15);
            s.hs.Start(s.host, Demo(15, 26));
            s.gs.Start(s.guest, Demo(15, 26));
            s.gs.playMs = 600000;
            s.Run(4000);
            CHECK(s.hs.waitingEnd);
            s.Run(7000);
            CHECK(s.hs.waitingEnd);
            s.Run(1500);
            CHECK(s.hs.done);
            CHECK(s.host.story.Barrier().Stats().endTimeouts == 1);
            CHECK(s.Released(s.guest, ReleasePhase::End));
        }
    }

    void TestBarrierDisconnect()
    {
        Scene s;
        s.Spectating(kBilly);
        s.link.SetRoom(s.host, 0);
        s.link.SetRoom(s.guest, 10);
        s.hs.Start(s.host, Demo(0, 7));
        s.Run(300);
        CHECK(s.host.story.Barrier().ShouldHold());
        s.link.Disconnect();
        CHECK(s.Released(s.host, ReleasePhase::Cancel));
        CHECK(s.Released(s.guest, ReleasePhase::Cancel));
        CHECK(!s.host.story.Barrier().ShouldHold() && !s.guest.story.Barrier().ShouldHold());
        s.Run(100);
        CHECK(s.hs.playing); // single-player from here
        // A new op while disconnected just runs.
        CHECK(s.guest.story.Barrier().OnLocalOp(Demo(10, 9), s.link.now, s.guest.out) == OpDecision::Run);

        // Disconnect mid-playback while the host waits at the end.
        Scene t;
        t.link.SetRoom(t.host, 15);
        t.link.SetRoom(t.guest, 15);
        t.hs.Start(t.host, Demo(15, 26));
        t.gs.Start(t.guest, Demo(15, 26));
        t.gs.playMs = 600000;
        t.Run(4000);
        CHECK(t.hs.waitingEnd);
        t.link.Disconnect();
        t.Run(100);
        CHECK(t.hs.done);
    }

    // ReplayQueue: a replay waits for as long as this player is in (loading into) its room.
    void TestReplayQueue()
    {
        TriggerFired t8;
        t8.seq = 1;
        t8.room = 6;
        t8.index = 8;
        t8.type = 6;
        t8.cls = TriggerClass::PlayerAuto;
        std::vector<ReadyReplay> ready;
        std::vector<DroppedReplay> dropped;
        // In the 8.3 s door into the room (the room is already the new one): kept, then run.
        {
            ReplayQueue q;
            uint32_t now = 0xFFFFFFFFu - 3000; // across the 32-bit clock's wrap
            q.Push(t8, now);
            for (uint32_t ms = 0; ms < 7000; ms += 16)
            {
                now += 16;
                q.Update(6, false, now, ready, dropped);
            }
            CHECK(ready.empty() && dropped.empty() && q.Size() == 1);
            now += 16;
            q.Update(6, true, now, ready, dropped);
            CHECK(ready.size() == 1 && ready[0].m.index == 8 && ready[0].waitedMs >= 7000 && dropped.empty() && q.Empty());
        }
        // Playable in the room at once: runs in that frame.
        {
            ready.clear();
            ReplayQueue q;
            q.Push(t8, 100);
            q.Update(6, true, 100, ready, dropped);
            CHECK(ready.size() == 1 && ready[0].waitedMs == 0 && q.Empty());
        }
        // Another room (the player isn't heading there): dropped after awayMs.
        {
            ready.clear();
            ReplayQueue q;
            q.Push(t8, 1000);
            q.Update(7, true, 5000, ready, dropped);
            CHECK(ready.empty() && dropped.empty());
            q.Update(7, true, 6001, ready, dropped);
            CHECK(dropped.size() == 1 && dropped[0].why == ReplayDrop::Away && q.Empty());
        }
        // In the room loading, then gone elsewhere: awayMs counts from the last frame in the room.
        {
            dropped.clear();
            ReplayQueue q;
            q.Push(t8, 1000);
            q.Update(6, false, 9000, ready, dropped);
            q.Update(7, true, 13000, ready, dropped);
            CHECK(dropped.empty() && q.Size() == 1);
            q.Update(7, true, 14001, ready, dropped);
            CHECK(dropped.size() == 1 && dropped[0].why == ReplayDrop::Away && ready.empty());
        }
        // A load that never ends: dropped after maxWaitMs.
        {
            dropped.clear();
            ReplayQueue q(ReplayQueueConfig{5000, 20000});
            q.Push(t8, 0);
            q.Update(6, false, 20000, ready, dropped);
            CHECK(dropped.empty());
            q.Update(6, false, 20001, ready, dropped);
            CHECK(dropped.size() == 1 && dropped[0].why == ReplayDrop::TooLong && ready.empty());
        }
    }

    // KeepReplay: the peer's run stays recent while its replay waits and runs, and a restart streak
    // after it stays the peer's (tr06 T8 ran a second time on the guest: its own run after the
    // replay's record expired, then once more after the replayed script ended).
    // A type 6 trigger's streak across an unrelated cutscene (Mixed door skip's leftover): tr06 T8 restarts every
    // frame on camera cut 0; Movie 8 (no trigger scans during it) lasts 6 s; T8's restart after it is a repeat.
    void TestTriggerWindowHoldsInCutscene()
    {
        TriggerConfig cfg;
        cfg.self = Player::Host;
        for (int hold = 0; hold < 2; hold++)
        {
            TriggerAuthority ta(cfg);
            ta.SetConnected(true);
            ta.SetRoom(Player::Host, 6);
            ta.SetRoom(Player::Guest, 6);
            Outbox out;
            uint32_t now = 20000;
            CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::RunAndBroadcast && out.size() == 1);
            for (int i = 0; i < 30; i++)
            {
                now += 16;
                ta.Update(now);
                CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::RunLocal);
            }
            // The cutscene: 6 s with no trigger scan.
            for (int i = 0; i < 375; i++)
            {
                now += 16;
                if (hold)
                    ta.HoldWindow(now);
                ta.Update(now);
            }
            now += 16;
            ta.Update(now);
            if (hold)
                CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::RunLocal && out.size() == 1);
            else
                CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::RunAndBroadcast && out.size() == 2); // the old behaviour
            // After the cutscene the window runs again: a condition false for a whole window ends the streak.
            now = RunFrames(ta, now, 1100);
            CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::RunAndBroadcast);
            // The peer's record holds still too: its run replayed here before the cutscene stays the peer's streak.
            TriggerAuthority g(TriggerConfig{Player::Guest});
            g.SetConnected(true);
            g.SetRoom(Player::Host, 6);
            g.SetRoom(Player::Guest, 6);
            TriggerFired f;
            f.seq = 1;
            f.room = 6;
            f.index = 8;
            f.type = 6;
            f.who = Player::Host;
            f.cls = TriggerClass::PlayerAuto;
            uint32_t t = 30000;
            CHECK(g.OnRemoteTrigger(f, t) == RemoteTriggerResult::Replay);
            for (int i = 0; i < 375; i++)
            {
                t += 16;
                if (hold)
                    g.HoldWindow(t);
                g.Update(t);
            }
            Outbox o;
            CHECK(g.OnLocalTrigger(6, 8, 6, 0, t + 16, o) == (hold ? TriggerDecision::Suppress : TriggerDecision::RunAndBroadcast));
        }
    }

    // A stalled frame (S1.warp-trigger, 16 Dec 2026): tr06 T8 replayed from the host, then restarted every frame on the
    // guest (camera cut 0; it exits on flag 73) and suppressed as the host's streak. A frame of 1.4 s (the game thread
    // stalled on the busy test machine) is one scan: the streak stays the host's, nothing is sent. A condition false for
    // a whole window of normal frames still ends it.
    void TestTriggerWindowStall()
    {
        for (int own = 0; own < 2; own++)
        {
            TriggerConfig cfg;
            cfg.self = Player::Guest;
            TriggerAuthority ta(cfg);
            ta.SetConnected(true);
            ta.SetRoom(Player::Guest, 6);
            ta.SetRoom(Player::Host, 6);
            Outbox out;
            uint32_t now = 830000;
            if (own)
                CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::RunAndBroadcast && out.size() == 1);
            else
            {
                TriggerFired f;
                f.seq = 1;
                f.room = 6;
                f.index = 8;
                f.type = 6;
                f.who = Player::Host;
                f.cls = TriggerClass::PlayerAuto;
                CHECK(ta.OnRemoteTrigger(f, now) == RemoteTriggerResult::Replay);
                CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::RunLocal); // the armed replay
            }
            const TriggerDecision repeat = own ? TriggerDecision::RunLocal : TriggerDecision::Suppress;
            for (int i = 0; i < 60; i++)
            {
                now += 16;
                ta.Update(now);
                CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == repeat);
            }
            // Stalls of 1.4 s and 2.1 s, each a single frame: the restart after each is still the same streak.
            for (uint32_t stall : {1400u, 2100u})
            {
                now += stall;
                CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == repeat); // the scan runs before the late-frame Update
                ta.Update(now);
                for (int i = 0; i < 30; i++)
                {
                    now += 16;
                    ta.Update(now);
                    CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == repeat);
                }
            }
            CHECK(out.size() == static_cast<size_t>(own));
            CHECK(ta.Stats().stalls == 2);
            // The condition false for a whole window of normal frames: the next start is a new run of this PC.
            for (int i = 0; i < 70; i++)
            {
                now += 16;
                ta.Update(now);
            }
            CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::RunAndBroadcast && out.size() == static_cast<size_t>(own) + 1);
        }
    }

    void TestTriggerKeepReplay()
    {
        TriggerConfig cfg;
        cfg.self = Player::Guest;
        TriggerAuthority ta(cfg);
        ta.SetConnected(true);
        ta.SetRoom(Player::Guest, 6);
        ta.SetRoom(Player::Host, 6);
        Outbox out;
        TriggerFired f;
        f.seq = 1;
        f.room = 6;
        f.index = 8;
        f.type = 6;
        f.who = Player::Host;
        f.cls = TriggerClass::PlayerAuto;
        uint32_t now = 10000;
        CHECK(ta.OnRemoteTrigger(f, now) == RemoteTriggerResult::Replay);
        // 7 s of door load: the glue keeps the record every frame.
        for (int i = 0; i < 440; i++)
        {
            now += 16;
            ta.Update(now);
            ta.KeepReplay(6, 8, now);
        }
        // The room is playable: this PC's scanner sees camera cut 0 before the replay starts.
        CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::Suppress);
        CHECK(ta.RanRecently(6, 8, now));
        // The replayed script runs 4 s (the movie, its end barrier).
        for (int i = 0; i < 250; i++)
        {
            now += 16;
            ta.Update(now);
            ta.KeepReplay(6, 8, now);
        }
        // It ended; the condition still holds: restarts every frame for 3 s, all suppressed.
        for (int i = 0; i < 190; i++)
        {
            now += 16;
            ta.Update(now);
            CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::Suppress);
        }
        CHECK(out.empty());
        // The condition false for a whole window: the next start is this player's own.
        now = RunFrames(ta, now, 1100);
        CHECK(ta.OnLocalTrigger(6, 8, 6, 0, now, out) == TriggerDecision::RunAndBroadcast && out.size() == 1);
        // This PC's own run of T8 (it arrived first): 9 s held at the movie, played, end barrier. Its
        // restart once the script ends is a repeat of that run, not a second one sent to the peer.
        {
            TriggerAuthority own(cfg);
            own.SetConnected(true);
            own.SetRoom(Player::Guest, 6);
            own.SetRoom(Player::Host, 6);
            Outbox o;
            uint32_t t = 50000;
            CHECK(own.OnLocalTrigger(6, 8, 6, 0, t, o) == TriggerDecision::RunAndBroadcast && o.size() == 1);
            for (int i = 0; i < 560; i++)
            {
                t += 16;
                own.Update(t);
                own.KeepRunning(6, 8, t); // the glue: a thread runs tr06 T8
            }
            t += 16;
            own.Update(t);
            CHECK(own.OnLocalTrigger(6, 8, 6, 0, t, o) == TriggerDecision::RunLocal && o.size() == 1);
            CHECK(own.Stats().repeats == 1);
            // KeepRunning adds nothing: another trigger with no record is a new run.
            own.KeepRunning(6, 9, t);
            CHECK(own.OnLocalTrigger(6, 9, 6, 0, t, o) == TriggerDecision::RunAndBroadcast && o.size() == 2);
        }
        // Without KeepReplay (the old glue) the record expired during the door.
        {
            TriggerAuthority old(cfg);
            old.SetConnected(true);
            old.SetRoom(Player::Guest, 6);
            old.SetRoom(Player::Host, 6);
            Outbox o2;
            CHECK(old.OnRemoteTrigger(f, 10000) == RemoteTriggerResult::Replay);
            uint32_t t = RunFrames(old, 10000, 7000);
            CHECK(old.OnLocalTrigger(6, 8, 6, 0, t, o2) == TriggerDecision::RunAndBroadcast);
        }
    }

    // Door skip on one PC (#138): the host's skipped door (1.4 s) arrives in tr06 first, runs T8 and
    // holds at Movie 2; the guest is still in its 8.3 s door into the same room (its room is tr06
    // 0.7 s into the door). The movie starts on both only once the guest is playable there and its
    // replayed T8 reached the op; nothing plays directly on the guest.
    void TestBarrierWaitsForDoorLoad()
    {
        Scene s;
        s.link.SetRoom(s.host, 31);
        s.link.SetRoom(s.guest, 31);
        s.Run(100);
        // The guest's door starts; the host's starts 200 ms later and ends first.
        s.guest.story.SetLocalPlayable(false, s.link.now);
        s.Run(200);
        s.host.story.SetLocalPlayable(false, s.link.now);
        s.Run(500);
        s.link.SetRoom(s.guest, 6); // 0.7 s into the guest's door
        s.link.SetRoom(s.host, 6);
        s.Run(900);
        s.host.story.SetLocalPlayable(true, s.link.now);
        // The host's T8 runs and reaches PlayMovie 2.
        CHECK(s.host.story.Triggers().OnLocalTrigger(6, 8, 6, 0, s.link.now, s.host.out) == TriggerDecision::RunAndBroadcast);
        LocalOp movie = Demo(6, 2, 0x359, 8);
        movie.kind = EventKind::Movie;
        s.hs.playMs = s.gs.playMs = 2000;
        s.hs.Start(s.host, movie);
        ReplayQueue q;
        std::vector<ReadyReplay> ready;
        std::vector<DroppedReplay> dropped;
        size_t seenReplays = 0;
        bool replayStarted = false;
        uint32_t guestDoorEnd = s.link.now + 6600; // the guest's door ends 8.3 s after it started
        uint32_t hostPlayedAt = 0, guestPlayedAt = 0;
        for (int i = 0; i < 1000 && !(s.hs.done && s.gs.done); i++)
        {
            s.Run(16);
            Peer& g = s.guest;
            for (; seenReplays < g.replays.size(); seenReplays++)
                q.Push(g.replays[seenReplays], s.link.now);
            if (!replayStarted && Reached(s.link.now, guestDoorEnd) && !g.story.Barrier().LocalPlayable())
                g.story.SetLocalPlayable(true, s.link.now);
            q.Update(g.room, g.story.Barrier().LocalPlayable(), s.link.now, ready, dropped);
            q.ForEach([&](const TriggerFired& r) { g.story.Triggers().KeepReplay(r.room, r.index, s.link.now); });
            if (!ready.empty() && !replayStarted)
            {
                replayStarted = true;
                CHECK(ready[0].waitedMs > 5000); // the old glue dropped it after 5 s
                s.gs.Start(g, movie);            // the replayed T8 reaches the op
            }
            if (replayStarted && !s.gs.done)
                g.story.Triggers().KeepReplay(6, 8, s.link.now);
            if (s.hs.playing && hostPlayedAt == 0)
                hostPlayedAt = s.link.now;
            if (s.gs.playing && guestPlayedAt == 0)
                guestPlayedAt = s.link.now;
            // While the guest loads: nothing plays, and its scanner would not start T8 as its own.
            if (!replayStarted)
                CHECK(!s.hs.playing && s.guest.directs.empty());
        }
        CHECK(replayStarted && dropped.empty());
        CHECK(hostPlayedAt != 0 && guestPlayedAt != 0 && Reached(hostPlayedAt, guestDoorEnd));
        CHECK(static_cast<int32_t>(guestPlayedAt - hostPlayedAt) <= 200 && static_cast<int32_t>(hostPlayedAt - guestPlayedAt) <= 200);
        CHECK(s.guest.directs.empty() && s.host.directs.empty());
        CHECK(s.hs.done && s.gs.done && !s.gs.skippedOp);
        // After the replayed script: the guest's scanner restarting T8 is still the host's run.
        CHECK(s.guest.story.Triggers().OnLocalTrigger(6, 8, 6, 0, s.link.now, s.guest.out) == TriggerDecision::Suppress);
    }

    // The same, but the guest has no script at the op (it missed the trigger): it plays directly,
    // and only directGraceMs after it became playable, not while it still loads.
    void TestBarrierDirectWaitsForLoad()
    {
        Scene s;
        s.link.SetRoom(s.host, 6);
        s.link.SetRoom(s.guest, 6);
        s.guest.story.SetLocalPlayable(false, s.link.now);
        s.Run(100);
        LocalOp movie = Demo(6, 2, 0x359, 8);
        movie.kind = EventKind::Movie;
        s.hs.Start(s.host, movie);
        s.Run(7000); // far past directGraceMs and scriptGraceMs
        CHECK(!s.hs.playing && s.guest.directs.empty() && s.guest.story.Barrier().Stage() == BarrierStage::WaitStart);
        CHECK(s.guest.story.Barrier().ShouldHold());
        s.guest.story.SetLocalPlayable(true, s.link.now);
        s.Run(300);
        CHECK(!s.hs.playing && s.guest.directs.empty()); // the grace counts from playable
        s.Run(500);
        CHECK(s.hs.playing && s.guest.directs.size() == 1);
        // A frame that isn't playable (a menu) once it was: the grace starts again.
        Scene t;
        t.link.SetRoom(t.host, 6);
        t.link.SetRoom(t.guest, 6);
        t.Run(1000);
        t.hs.Start(t.host, movie);
        t.Run(300);
        t.guest.story.SetLocalPlayable(false, t.link.now);
        t.Run(1000);
        CHECK(!t.hs.playing);
        t.guest.story.SetLocalPlayable(true, t.link.now);
        t.Run(300);
        CHECK(!t.hs.playing);
        t.Run(400);
        CHECK(t.hs.playing && t.guest.directs.size() == 1);
    }

    void TestBarrierTwoRooms()
    {
        // The guest's script is held at its own event in room 91 when the host's event in room 65
        // starts: the guest sits the host's event out (not pulled), then its own event runs and
        // pulls the host.
        Scene s;
        s.link.SetRoom(s.host, 65);
        s.link.SetRoom(s.guest, 91);
        s.gs.Start(s.guest, Demo(91, 59));
        s.hs.Start(s.host, Demo(65, 52));
        s.Run(600);
        // The host's event: either one went first; both must finish without a deadlock.
        s.Run(20000);
        CHECK(s.hs.done || s.hs.skippedOp);
        CHECK(s.gs.done || s.gs.skippedOp);
        CHECK(!s.host.story.Barrier().ShouldHold() && !s.guest.story.Barrier().ShouldHold());
        CHECK(s.host.story.Barrier().Stats().events == 2);
        CHECK(s.host.story.Barrier().Stats().startTimeouts == 0);
    }

    // ---- Split policy -----------------------------------------------------------------------------

    void TestSplitTable()
    {
        // Every story split 1..11 has rows; every row is valid.
        std::set<int> splits;
        for (const SplitRule& r : SplitTable())
        {
            splits.insert(static_cast<int>(r.split));
            // A row's action goes out in a directive only when the row changes roles: the local-only actions (BothNear,
            // GatherHere) are kept to rows that change none.
            bool sent = r.rebecca != Role::Unchanged || r.billy != Role::Unchanged;
            CHECK(ValidSplit(static_cast<uint8_t>(r.split)) && ValidOp(static_cast<uint8_t>(r.op)) &&
                  (ValidAction(static_cast<uint8_t>(r.action)) || (!sent && static_cast<uint8_t>(r.action) <= 11)));
            CHECK(r.room == kNoRoom || r.room < kRoomCount);
            CHECK(r.what && r.what[0]);
            // A row that starts a spectate says when it ends, and that split ends it.
            if (r.action == CoopAction::SpectateBegin && r.split != SplitId::None)
            {
                CHECK(r.endsAt != SplitId::None);
                bool ends = std::any_of(SplitTable().begin(), SplitTable().end(), [&](const SplitRule& e) {
                    return e.split == r.endsAt && (e.action == CoopAction::SpectateEnd || (e.rebecca == Role::Play && e.billy == Role::Play));
                });
                CHECK(ends);
            }
        }
        for (int i = 1; i <= 11; i++)
            CHECK(splits.count(i) == 1);

        // Lookups.
        const SplitRule* r = FindSplitRule(rooms::ch03, 2, SplitOp::SubDelete);
        CHECK(r && r->split == SplitId::CableCar && r->billy == Role::Spectate && r->endsAt == SplitId::PlantReunion);
        r = FindSplitRule(rooms::pl0f, 4, SplitOp::TraceOn);
        CHECK(r && r->split == SplitId::PlantReunion && r->action == CoopAction::SpectateEnd);
        r = FindSplitRule(rooms::sh1d, 15, SplitOp::CharChange2);
        CHECK(r && r->split == SplitId::Centurion && r->rebecca == Role::Spectate && r->forced == kBilly);
        r = FindSplitRule(rooms::tr00, 3, SplitOp::CharChange2);
        CHECK(r && r->split == SplitId::TrainBrake && r->roleFlag == 109);
        r = FindSplitRule(rooms::sh1a, 13, SplitOp::TraceOff); // any-trigger row
        CHECK(r && r->split == SplitId::PuzzleTraceOff);
        r = FindSplitRule(30, 1, SplitOp::CharChange2); // generic
        CHECK(r && r->split == SplitId::None && r->action == CoopAction::KeepOwn);
        r = FindSplitRule(30, 1, SplitOp::SubAreaCheck);
        CHECK(r && r->action == CoopAction::BothPresent);
        r = FindSplitRule(30, 1, SplitOp::TraceCheck);
        CHECK(r && r->action == CoopAction::NotFollowing);
        r = FindSplitRule(rooms::tr02, 1, SplitOp::TraceCheck);
        CHECK(r && r->action == CoopAction::BothReady);
        r = FindSplitRule(30, 1, SplitOp::GameOver);
        CHECK(r && r->action == CoopAction::EndBoth);
        r = FindSplitRule(30, 1, SplitOp::TimeAttack);
        CHECK(r && r->action == CoopAction::HostTimer);
        CHECK(FindSplitRule(kNoRoom, kNoTrigger, SplitOp::Start)->split == SplitId::PreJoin);
        CHECK(FindSplitRule(30, 1, SplitOp::None) == nullptr);
    }

    // 16 Dec 2026 session (items 10, 14): the doors both players go through together.
    void TestTogetherDoors()
    {
        const TogetherDoor* d = FindTogetherDoor(rooms::tr02, 1);
        CHECK(d && d->toRoom == rooms::tr01 && d->toEntry == 1 && d->model == 7 && d->direction == 1 && d->gate == TogetherGate::Check);
        d = FindTogetherDoor(rooms::tr01, 1);
        CHECK(d && d->toRoom == rooms::tr00 && d->toEntry == 0 && d->gate == TogetherGate::Start);
        d = FindTogetherDoor(rooms::tr00, 2);
        CHECK(d && d->toRoom == rooms::sh1e && d->gate == TogetherGate::None);
        d = FindTogetherDoor(rooms::sh1f, 4);
        CHECK(d && d->toRoom == rooms::sh00 && d->toEntry == 3 && d->model == 89 && d->gate == TogetherGate::Check);
        CHECK(FindTogetherDoorTo(rooms::sh00, 3) == d && FindTogetherDoorTo(rooms::sh00, 0) == nullptr);
        CHECK(FindTogetherDoor(rooms::dm0b, 5) == nullptr && FindTogetherDoor(rooms::tr02, 2) == nullptr);
        // Every Check door's partner check answers BothReady.
        for (const TogetherDoor& t : TogetherDoors())
            if (t.gate == TogetherGate::Check)
            {
                const SplitRule* r = FindSplitRule(t.room, t.trigger, SplitOp::SubAreaCheck);
                CHECK(r && r->action == CoopAction::BothReady);
            }

        Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
        Link link{host, guest};
        auto noFlags = [](uint16_t) { return false; };
        float pos[3] = {1, 2, 3};
        link.Connect();
        link.Run(100);
        auto& hp = host.story.Splits();
        // The gate: open once both players actioned the door (DoorHandshake's go), not because both are in the room
        // or close (17 Dec 2026). 16 Dec: each PC said "both in the room" at its own moment, and the guest went on alone.
        link.SetRoom(host, rooms::tr02);
        link.SetRoom(guest, rooms::tr02);
        SplitOutcome o = hp.OnLocalOp(rooms::tr02, 1, SplitOp::SubAreaCheck, noFlags, pos, 0, host.out);
        CHECK(o.action == CoopAction::BothReady && o.result == 0 && !o.runOriginal);
        CHECK(!hp.TogetherGateOpen(rooms::tr02, 1));
        hp.SetDoorGo(rooms::tr02, 1);
        CHECK(hp.OnLocalOp(rooms::tr02, 1, SplitOp::SubAreaCheck, noFlags, pos, 0, host.out).result == 1);
        CHECK(hp.OnLocalOp(rooms::tr02, 1, SplitOp::TraceCheck, noFlags, pos, 0, host.out).result == 1);
        CHECK(!hp.TogetherGateOpen(rooms::sh1f, 4)); // the go is that door's only
        hp.ClearDoorGo();
        CHECK(!hp.TogetherGateOpen(rooms::tr02, 1));
        // The other one already through the door: open from anywhere.
        link.SetRoom(guest, rooms::tr01);
        CHECK(hp.TogetherGateOpen(rooms::tr02, 1));
        // The door op: the other player is pulled through the same door (entry set), not when it is there already.
        host.out.clear();
        CHECK(!hp.OnTogetherDoor(rooms::tr02, 1, host.out) && host.out.empty());
        link.SetRoom(guest, rooms::tr02);
        CHECK(hp.OnTogetherDoor(rooms::tr02, 1, host.out));
        CHECK(!hp.OnTogetherDoor(rooms::tr02, 2, host.out)); // not a together door
        link.Flush();
        link.Run(100);
        CHECK(guest.pulls.size() == 1 && guest.pulls[0].room == rooms::tr01 && guest.pulls[0].entry == 1 &&
              guest.pulls[0].reason == PullReason::Split);
        // tr00 T3 (the softlock's fallback): before the brake (Flag 121) the other player is pulled in, once while it
        // stays in the room it was in; not once the brake started, and not with both there.
        link.SetRoom(host, rooms::tr00);
        link.SetRoom(guest, rooms::tr01);
        host.out.clear();
        o = hp.OnLocalOp(rooms::tr00, 3, SplitOp::SubAreaCheck, noFlags, pos, 0, host.out);
        CHECK(o.action == CoopAction::GatherHere && o.result == 0 && o.pulled && host.out.size() == 1);
        o = hp.OnLocalOp(rooms::tr00, 3, SplitOp::SubAreaCheck, noFlags, pos, 0, host.out);
        CHECK(o.result == 0 && !o.pulled && host.out.size() == 1);
        auto brake = [](uint16_t f) { return f == flags::kBrakeStarted; };
        link.SetRoom(guest, rooms::tr02);
        o = hp.OnLocalOp(rooms::tr00, 3, SplitOp::SubAreaCheck, brake, pos, 0, host.out);
        CHECK(o.result == 0 && !o.pulled);
        link.SetRoom(guest, rooms::tr00);
        o = hp.OnLocalOp(rooms::tr00, 3, SplitOp::SubAreaCheck, noFlags, pos, 0, host.out);
        CHECK(o.result == 1 && !o.pulled);
    }

    // Ted, 17 Dec 2026 ("like RE5"): a together door goes once both players actioned it. The first one is ready there
    // and can cancel; the host decides the go; the guest acks only while still ready.
    void TestDoorHandshake()
    {
        DoorReady m{rooms::tr02, 1, DoorSignal::Go, 7}, md;
        CHECK(Decode(Encode(m), md) && md.room == rooms::tr02 && md.trigger == 1 && md.signal == DoorSignal::Go && md.serial == 7);
        CHECK(Encode(m).size() == 8);
        CHECK(!Decode(Encode(DoorReady{rooms::tr02, kNoTrigger, DoorSignal::Ready, 0}), md));
        CHECK(!Decode(Encode(DoorReady{kNoRoom, 1, DoorSignal::Ready, 0}), md));
        CHECK(!Decode(Encode(DoorReady{rooms::tr02, 1, static_cast<DoorSignal>(5), 0}), md));
        CHECK(!Decode(Encode(DoorReady{rooms::tr02, 1, static_cast<DoorSignal>(0), 0}), md));

        const uint16_t room = rooms::tr02;
        const uint8_t trig = 1;
        auto steps = [](const Peer& p, DoorStep s) {
            return std::count_if(p.doors.begin(), p.doors.end(), [s](const StoryApply::DoorHeard& h) { return h.step == s; });
        };
        // The first player actions, the other one sees it; the second actions: the host goes, the guest is taken through.
        for (int hostFirst = 0; hostFirst < 2; hostFirst++)
        {
            Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
            Link link{host, guest};
            link.Connect();
            link.Run(100);
            auto& hd = host.story.Doors();
            auto& gd = guest.story.Doors();
            Peer& first = hostFirst ? host : guest;
            Peer& second = hostFirst ? guest : host;
            first.story.Doors().OnLocalAction(room, trig, link.now, first.out);
            first.story.Doors().OnLocalAction(room, trig, link.now + 16, first.out); // again each frame: nothing new
            link.Flush();
            link.Run(200);
            CHECK(first.story.Doors().Local().At(room, trig) && second.story.Doors().Remote().At(room, trig));
            CHECK(!hd.Going() && !gd.Going() && steps(host, DoorStep::Go) == 0 && steps(guest, DoorStep::Through) == 0);
            CHECK(first.doors.empty() && second.doors.size() == 1); // one Ready
            second.story.Doors().OnLocalAction(room, trig, link.now, second.out);
            link.Flush();
            link.Run(300);
            CHECK(steps(host, DoorStep::Go) == 1 && steps(guest, DoorStep::Through) == 1);
            CHECK(!hd.Local().on && !hd.Going() && gd.Going() && !gd.Local().on);
            CHECK(!gd.Cancel(guest.out) && guest.out.empty()); // taken through: no cancel now
            gd.EndGoing();
            CHECK(!gd.Going());
        }
        // Both in the same frame: one go.
        {
            Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
            Link link{host, guest};
            link.Connect();
            link.Run(100);
            host.story.Doors().OnLocalAction(room, trig, link.now, host.out);
            guest.story.Doors().OnLocalAction(room, trig, link.now, guest.out);
            link.Flush();
            link.Run(400);
            CHECK(steps(host, DoorStep::Go) == 1 && steps(guest, DoorStep::Through) == 1);
        }
        // A cancel: the other side forgets it; nothing goes.
        {
            Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
            Link link{host, guest};
            link.Connect();
            link.Run(100);
            guest.story.Doors().OnLocalAction(room, trig, link.now, guest.out);
            link.Flush();
            link.Run(200);
            CHECK(host.story.Doors().Remote().At(room, trig));
            CHECK(guest.story.Doors().Cancel(guest.out) && !guest.story.Doors().Local().on);
            CHECK(!guest.story.Doors().Cancel(guest.out)); // once
            link.Flush();
            link.Run(200);
            CHECK(!host.story.Doors().Remote().on);
            host.story.Doors().OnLocalAction(room, trig, link.now, host.out);
            link.Flush();
            link.Run(300);
            CHECK(steps(host, DoorStep::Go) == 0 && host.story.Doors().Local().on && guest.story.Doors().Remote().At(room, trig));
        }
        // The guest cancels just as the host actions (the host's Go crosses the guest's Cancel): no go, and the host is
        // the one waiting now.
        {
            Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
            Link link{host, guest};
            link.Connect();
            link.Run(100);
            guest.story.Doors().OnLocalAction(room, trig, link.now, guest.out);
            link.Flush();
            link.Run(200);
            host.story.Doors().OnLocalAction(room, trig, link.now, host.out); // Go out
            CHECK(host.story.Doors().Going());
            CHECK(guest.story.Doors().Cancel(guest.out)); // before the Go arrives
            link.Flush();
            link.Run(400);
            CHECK(steps(host, DoorStep::Go) == 0 && steps(guest, DoorStep::Through) == 0);
            CHECK(!host.story.Doors().Going() && host.story.Doors().Local().At(room, trig) && !host.story.Doors().Remote().on);
            CHECK(guest.story.Doors().Remote().At(room, trig) && !guest.story.Doors().Local().on);
            // The guest actions again: now they go.
            guest.story.Doors().OnLocalAction(room, trig, link.now, guest.out);
            link.Flush();
            link.Run(400);
            CHECK(steps(host, DoorStep::Go) == 1 && steps(guest, DoorStep::Through) == 1);
        }
        // The host can't cancel while its Go is out; different doors never go; a disconnect ends everything.
        {
            Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
            Link link{host, guest};
            link.Connect();
            link.Run(100);
            guest.story.Doors().OnLocalAction(rooms::sh1f, 4, link.now, guest.out);
            host.story.Doors().OnLocalAction(room, trig, link.now, host.out);
            link.Flush();
            link.Run(300);
            CHECK(steps(host, DoorStep::Go) == 0 && !host.story.Doors().Going());
            CHECK(host.story.Doors().Remote().At(rooms::sh1f, 4) && guest.story.Doors().Remote().At(room, trig));
            CHECK(host.story.Doors().Cancel(host.out));
            guest.story.Doors().Cancel(guest.out);
            link.Flush();
            link.Run(200);
            guest.story.Doors().OnLocalAction(room, trig, link.now, guest.out);
            link.Flush();
            link.Run(200);
            host.story.Doors().OnLocalAction(room, trig, link.now, host.out);
            CHECK(host.story.Doors().Going() && !host.story.Doors().Cancel(host.out));
            // No answer (the link is down): the go times out; a disconnect clears both sides.
            host.story.Doors().Update(link.now + DoorHandshake::kGoTimeoutMs + 1);
            CHECK(!host.story.Doors().Going() && host.story.Doors().Local().on);
            link.Disconnect();
            CHECK(!host.story.Doors().Local().on && !host.story.Doors().Remote().on && !guest.story.Doors().Local().on);
            host.out.clear();
            host.story.Doors().OnLocalAction(room, trig, link.now, host.out);
            CHECK(!host.story.Doors().Local().on && host.out.empty()); // not connected: no ready state
        }
    }
    // 16 Dec 2026 session (items 12, 21): events both players see wherever they are.
    void TestTogetherEvents()
    {
        CHECK(TogetherEventOf(rooms::tr00, 2) == TogetherEvent::Pull);
        CHECK(TogetherEventOf(rooms::dm02, 5) == TogetherEvent::Watch);
        CHECK(TogetherEventOf(rooms::tr00, 3) == TogetherEvent::No && TogetherEventOf(kNoRoom, kNoTrigger) == TogetherEvent::No);
        // Pull: the train crash at the brake (the host) pulls the runner in from tr0a; then it plays on both.
        {
            Scene s;
            s.link.SetRoom(s.host, rooms::tr00);
            s.link.SetRoom(s.guest, rooms::tr0a);
            s.hs.Start(s.host, Demo(rooms::tr00, 20, 0x196, 2));
            s.Run(200);
            CHECK(!s.hs.playing && s.guest.pulls.size() == 1 && s.guest.pulls[0].room == rooms::tr00 &&
                  s.guest.pulls[0].reason == PullReason::Event);
            s.Run(2500);
            CHECK(s.guest.room == rooms::tr00 && s.hs.playing && s.gd.plays == 1);
        }
        // Watch: Rebecca's fall (Movie 17 in dm02) on the host; Billy's player in dm0b watches it there: waited for,
        // not pulled, played directly, still in dm0b.
        {
            Scene s;
            s.link.SetRoom(s.host, rooms::dm02);
            s.link.SetRoom(s.guest, rooms::dm0b);
            LocalOp movie = Demo(rooms::dm02, 17, 0x654, 5);
            movie.kind = EventKind::Movie;
            s.hs.Start(s.host, movie);
            s.Run(100);
            CHECK(!s.hs.playing && s.guest.pulls.empty());
            s.Run(1200);
            CHECK(s.hs.playing && s.guest.directs.size() == 1 && s.guest.directs[0].id == 17 && s.gd.plays == 1);
            CHECK(s.guest.room == rooms::dm0b && s.host.story.Barrier().Stats().pulls == 0);
            s.Run(6000);
            CHECK(s.hs.done && !s.guest.story.Barrier().ShouldHold());
        }
        // Watch with the roles the other way (the guest plays Rebecca): the host watches from dm0b.
        {
            Scene s;
            s.link.SetRoom(s.host, rooms::dm0b);
            s.link.SetRoom(s.guest, rooms::dm02);
            s.gs.Start(s.guest, Demo(rooms::dm02, 57, 0x659, 5));
            s.Run(1500);
            CHECK(s.gs.playing && s.host.directs.size() == 1 && s.host.directs[0].id == 57 && s.host.pulls.empty());
            CHECK(s.host.room == rooms::dm0b);
        }
    }

    void TestSplitPolicy()
    {
        Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
        Link link{host, guest};
        auto noFlags = [](uint16_t) { return false; };
        float pos[3] = {1, 2, 3};

        // Not connected: ops run as is.
        SplitOutcome o = guest.story.Splits().OnLocalOp(rooms::ch03, 2, SplitOp::SubDelete, noFlags, pos, 0, guest.out);
        CHECK(o.runOriginal && o.action == CoopAction::RunAsIs);

        link.Connect();
        CHECK(guest.directives.empty());
        link.Run(100);
        CHECK(guest.directives.size() == 1 && guest.directives[0].phase == DirectivePhase::State); // host state on connect

        link.SetRoom(host, rooms::ch03);
        link.SetRoom(guest, rooms::ch03);
        // ch03 T2 gate: SubAreaCheck against real players.
        o = host.story.Splits().OnLocalOp(rooms::ch03, 2, SplitOp::SubAreaCheck, noFlags, pos, 0, host.out);
        CHECK(!o.runOriginal && o.result == 1);
        // TraceCheck: the other player never follows this PC's player through a door, also with both in the room
        // (sh12 T4 / dm0a T4 must not clear their room's flags under the player who stays); tr02 T1's gate keeps
        // "both in the room".
        o = host.story.Splits().OnLocalOp(rooms::ch03, 4, SplitOp::TraceCheck, noFlags, pos, 0, host.out);
        CHECK(!o.runOriginal && o.result == 0 && o.action == CoopAction::NotFollowing);
        link.SetRoom(host, rooms::tr02);
        link.SetRoom(guest, rooms::tr02);
        o = host.story.Splits().OnLocalOp(rooms::tr02, 1, SplitOp::TraceCheck, noFlags, pos, 0, host.out);
        CHECK(!o.runOriginal && o.result == 0 && o.action == CoopAction::BothReady); // both there, neither actioned it
        host.story.Splits().SetDoorGo(rooms::tr02, 1);
        o = host.story.Splits().OnLocalOp(rooms::tr02, 1, SplitOp::TraceCheck, noFlags, pos, 0, host.out);
        CHECK(o.result == 1);
        host.story.Splits().ClearDoorGo();
        link.SetRoom(host, rooms::ch03);
        link.SetRoom(guest, rooms::ch03);
        // CharChange2 forcing Rebecca: the Rebecca PC goes on, the Billy PC ends its script copy.
        o = host.story.Splits().OnLocalOp(rooms::ch03, 2, SplitOp::CharChange2, noFlags, pos, 0, host.out);
        CHECK(!o.runOriginal && !o.endScript);
        o = guest.story.Splits().OnLocalOp(rooms::ch03, 2, SplitOp::CharChange2, noFlags, pos, 0, guest.out);
        CHECK(!o.runOriginal && o.endScript);
        // SubDelete on the Rebecca PC deletes Billy's puppet; Billy's PC spectates.
        o = host.story.Splits().OnLocalOp(rooms::ch03, 2, SplitOp::SubDelete, noFlags, pos, 0, host.out);
        CHECK(o.runOriginal && o.rolesChanged && o.action == CoopAction::SpectateBegin);
        CHECK(host.story.Splits().RoleOf(kBilly) == Role::Spectate && host.story.Splits().EndsAt(kBilly) == SplitId::PlantReunion);
        link.Run(100);
        CHECK(guest.directives.size() == 2 && guest.directives[1].billy == Role::Spectate);
        CHECK(guest.story.Splits().LocalSpectating());
        // The Billy PC's own copy of the op must not delete Rebecca's puppet; roles already set.
        o = guest.story.Splits().OnLocalOp(rooms::ch03, 2, SplitOp::SubDelete, noFlags, pos, 0, guest.out);
        CHECK(!o.runOriginal && !o.rolesChanged);
        // The spectator follows Rebecca room to room.
        link.SetRoom(host, rooms::ch03 + 2);
        link.Run(50);
        CHECK(guest.apply.spectatorWarp == kNoRoom); // collected; check the live value
        CHECK(guest.story.Splits().SpectatorWarp() == rooms::ch03 + 2);
        CHECK(host.story.Splits().SpectatorWarp() == kNoRoom);
        // Rejoin in pl0f T4.
        link.SetRoom(host, rooms::pl0f);
        link.SetRoom(guest, rooms::pl0f);
        o = host.story.Splits().OnLocalOp(rooms::pl0f, 4, SplitOp::TraceOn, noFlags, pos, 0, host.out);
        CHECK(!o.runOriginal && o.rolesChanged);
        link.Run(100);
        CHECK(!guest.story.Splits().LocalSpectating() && guest.story.Splits().RoleOf(kBilly) == Role::Play);
        CHECK(guest.story.Splits().EndsAt(kBilly) == SplitId::None);
        // The cable car's spectator was never out of the world on the Rebecca PC (its unit is deleted there).
        CHECK(!host.story.Splits().PeerOutOfWorld() && !guest.story.Splits().PeerOutOfWorld());

        // The basement fall: the Rebecca PC (host) spectates; on the Billy PC her unit is out of the world
        // (dm05) until the rescue, on her own PC nothing is hidden by this rule.
        link.SetRoom(host, rooms::dm02);
        link.SetRoom(guest, rooms::dm0b);
        o = host.story.Splits().OnLocalOp(rooms::dm02, 5, SplitOp::CharChange2, noFlags, pos, 0, host.out);
        CHECK(o.endScript && o.rolesChanged && host.story.Splits().LocalSpectating());
        link.Run(100);
        CHECK(guest.story.Splits().RoleOf(kRebecca) == Role::Spectate);
        CHECK(guest.story.Splits().PeerOutOfWorld() && !host.story.Splits().PeerOutOfWorld());
        o = guest.story.Splits().OnLocalOp(rooms::dm05, 5, SplitOp::TraceOn, noFlags, pos, 0, guest.out);
        CHECK(o.rolesChanged && !guest.story.Splits().PeerOutOfWorld());
        link.Run(100);
        CHECK(!host.story.Splits().LocalSpectating());

        // Train brake: Flag 109 = 1 -> Billy runs, Rebecca waits.
        o = guest.story.Splits().OnLocalOp(rooms::tr00, 3, SplitOp::CharChange2, [](uint16_t f) { return f == 109; }, pos, 0, guest.out);
        CHECK(!o.runOriginal && !o.endScript);
        CHECK(guest.story.Splits().RoleOf(kRebecca) == Role::Wait && guest.story.Splits().RoleOf(kBilly) == Role::Play);
        link.Run(100);
        CHECK(host.story.Splits().RoleOf(kRebecca) == Role::Wait);
        o = host.story.Splits().OnLocalOp(rooms::tr0a, 5, SplitOp::CharChange2, noFlags, pos, 0, host.out);
        CHECK(host.story.Splits().RoleOf(kRebecca) == Role::Play);

        // SubMove with the other player elsewhere: pull it here (either direction).
        link.SetRoom(host, rooms::tr00);
        link.SetRoom(guest, rooms::tr0a);
        o = host.story.Splits().OnLocalOp(rooms::tr00, 2, SplitOp::SubMove, noFlags, pos, 0.5f, host.out);
        CHECK(!o.runOriginal && o.pulled);
        link.Run(100);
        CHECK(guest.pulls.size() == 1 && guest.pulls[0].reason == PullReason::Split && guest.pulls[0].room == rooms::tr00 && guest.pulls[0].pos[1] == 2);
        link.Run(2000);
        CHECK(guest.room == rooms::tr00);
        o = guest.story.Splits().OnLocalOp(rooms::tr00, 2, SplitOp::SubMove, noFlags, pos, 0, guest.out);
        CHECK(!o.pulled); // both there already
        // SubAreaCheck with one player missing.
        link.SetRoom(guest, rooms::tr0a);
        o = host.story.Splits().OnLocalOp(rooms::tr02, 1, SplitOp::SubAreaCheck, noFlags, pos, 0, host.out);
        CHECK(o.result == 0);
        // TraceOff / TraceOn of a puzzle: skipped.
        o = host.story.Splits().OnLocalOp(rooms::bt02, 6, SplitOp::TraceOff, noFlags, pos, 0, host.out);
        CHECK(!o.runOriginal && o.action == CoopAction::Skip && !o.rolesChanged);

        // A repeated directive seq is ignored.
        SplitDirective d;
        d.seq = 1;
        d.split = SplitId::Centurion;
        d.rebecca = Role::Spectate;
        d.billy = Role::Play;
        CHECK(!guest.story.Splits().OnDirective(d)); // seq 1 already seen (state on connect)

        // Roles from flags after a load.
        SplitPolicy sp(Player::Guest, kBilly);
        sp.FromFlags([](uint16_t) { return false; });
        CHECK(sp.RoleOf(kBilly) == Role::Spectate && sp.EndsAt(kBilly) == SplitId::TrainPartner && sp.Current() == SplitId::PreJoin);
        sp.FromFlags([](uint16_t f) { return f == 99 || f == 178; });
        CHECK(sp.RoleOf(kRebecca) == Role::Spectate && sp.RoleOf(kBilly) == Role::Play && sp.EndsAt(kRebecca) == SplitId::CenturionDead);
        sp.FromFlags([](uint16_t f) { return f == 99 || f == 192; });
        CHECK(sp.RoleOf(kRebecca) == Role::Spectate && sp.EndsAt(kRebecca) == SplitId::BasementRescue);
        sp.FromFlags([](uint16_t f) { return f == 99 || f == 217; });
        CHECK(sp.RoleOf(kBilly) == Role::Spectate && sp.Current() == SplitId::CableCar);
        sp.FromFlags([](uint16_t f) { return f == 99 || f == 217 || f == 258; });
        CHECK(sp.RoleOf(kBilly) == Role::Play && sp.RoleOf(kRebecca) == Role::Play);
        sp.FromFlags([](uint16_t f) { return f == 99 || f == 121; });
        CHECK(sp.RoleOf(kBilly) == Role::Wait && sp.RoleOf(kRebecca) == Role::Play);

        // Alone in a split: only the caged Rebecca's player goes on with the other character (Billy), as
        // single-player does; Billy's player in the Centurion's split, and the spectators of the other
        // splits (Rebecca fallen into dm05, Billy deleted at the cable car or not joined yet), don't.
        auto caged = [](uint16_t f) { return f == 99 || f == 178; };
        SplitPolicy reb(Player::Host, kRebecca), bil(Player::Guest, kBilly);
        reb.FromFlags(caged);
        bil.FromFlags(caged);
        CHECK(reb.SoloPlaysOther() && !bil.SoloPlaysOther());
        // The caged Rebecca's place, only for her own (spectating) PC and only in sh1d / sh2a (base room 65).
        float place[3] = {};
        float placeYaw = -1;
        CHECK(reb.SpectatorPlace(rooms::sh1d, place, placeYaw) && place[0] == 2904.0f && place[1] == 2275.0f && place[2] == 1745.0f);
        CHECK(!reb.SpectatorPlace(rooms::sh1d + 1, place, placeYaw) && !bil.SpectatorPlace(rooms::sh1d, place, placeYaw));
        reb.FromFlags([](uint16_t f) { return f == 99 || f == 178 || f == 177; }); // the Centurion is dead
        CHECK(!reb.SoloPlaysOther());
        reb.FromFlags([](uint16_t f) { return f == 99 || f == 192; });
        CHECK(!reb.SoloPlaysOther() && !reb.SpectatorPlace(rooms::sh1d, place, placeYaw));
        bil.FromFlags([](uint16_t f) { return f == 99 || f == 217; });
        CHECK(!bil.SoloPlaysOther());
        bil.FromFlags([](uint16_t) { return false; });
        CHECK(!bil.SoloPlaysOther());

        // Before the join the spectator's character is the story's NPC (tr08 after Demo 2): not parked. Only
        // the spectator's own PC, only that split (not the cable car's, the fall's or the cage's).
        CHECK(bil.LocalIsStoryNpc());
        SplitPolicy rebNew(Player::Host, kRebecca);
        rebNew.FromFlags([](uint16_t) { return false; });
        CHECK(!rebNew.LocalIsStoryNpc());
        bil.FromFlags([](uint16_t f) { return f == 99; });
        CHECK(!bil.LocalIsStoryNpc());
        bil.FromFlags([](uint16_t f) { return f == 99 || f == 217; });
        CHECK(bil.LocalSpectating() && !bil.LocalIsStoryNpc());
        reb.FromFlags(caged);
        CHECK(reb.LocalSpectating() && !reb.LocalIsStoryNpc());
        reb.FromFlags([](uint16_t f) { return f == 99 || f == 192; });
        CHECK(reb.LocalSpectating() && !reb.LocalIsStoryNpc());
    }

    // ---- Game over --------------------------------------------------------------------------------

    void TestGameOver()
    {
        GameOverPolicy host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
        host.SetConnected(true);
        guest.SetConnected(true);
        Outbox out;

        // The guest dies: the host starts its game over once.
        guest.OnLocalDeath(combat::DeathCause::Enemy, enemy::EnemyNetId::Arranged(50, 3), 100, out);
        CHECK(guest.Over() && guest.WhoDied() == kBilly);
        CHECK(out.size() == 2 && out[0].type == 0x1D4 && out[1].type == 0x1D5);
        combat::PlayerDied died;
        combat::GameOver over;
        CHECK(combat::Decode(out[0].payload, died) && died.character == kBilly);
        CHECK(combat::Decode(out[1].payload, over) && over.reason == combat::GameOverReason::PlayerDied);
        CHECK(host.OnRemoteDied(died) == GameOverAction::StartGameOver);
        CHECK(host.OnRemoteGameOver(over) == GameOverAction::None); // once
        CHECK(host.Over() && host.WhoDied() == kBilly);
        // A second local death while over sends nothing.
        out.clear();
        guest.OnLocalDeath(combat::DeathCause::Enemy, {}, 101, out);
        CHECK(out.empty());

        // The guest asks to retry: the host sees it, decides; then both retry.
        CHECK(guest.Choose(true, 200, out) == GameOverAction::None);
        CHECK(out.size() == 1 && combat::Decode(out[0].payload, over));
        CHECK(host.OnRemoteGameOver(over) == GameOverAction::PeerChoice);
        out.clear();
        CHECK(host.Choose(true, 210, out) == GameOverAction::Retry);
        CHECK(combat::Decode(out[0].payload, over) && guest.OnRemoteGameOver(over) == GameOverAction::Retry);
        host.Reset();
        guest.Reset();
        CHECK(!host.Over() && !guest.Over());

        // Both die in the same frame: each starts its game over once.
        out.clear();
        Outbox out2;
        host.OnLocalDeath(combat::DeathCause::Poison, {}, 300, out);
        guest.OnLocalDeath(combat::DeathCause::Enemy, {}, 300, out2);
        CHECK(combat::Decode(out2[0].payload, died) && host.OnRemoteDied(died) == GameOverAction::None);
        CHECK(combat::Decode(out[0].payload, died) && guest.OnRemoteDied(died) == GameOverAction::None);

        // A script GameOver (the basement Alone timer) on the host.
        host.Reset();
        guest.Reset();
        out.clear();
        host.OnLocalGameOverOp(400, out);
        CHECK(out.size() == 1 && combat::Decode(out[0].payload, over) && over.character == 0);
        CHECK(guest.OnRemoteGameOver(over) == GameOverAction::StartGameOver);
        // The host quits: the guest goes too.
        out.clear();
        CHECK(host.Choose(false, 500, out) == GameOverAction::Quit);
        CHECK(combat::Decode(out[0].payload, over) && guest.OnRemoteGameOver(over) == GameOverAction::Quit);

        // Not connected: nothing sent, the local choice is final.
        GameOverPolicy solo(Player::Guest, kBilly);
        out.clear();
        solo.OnLocalDeath(combat::DeathCause::Other, {}, 1, out);
        CHECK(out.empty() && solo.Over());
        CHECK(solo.Choose(true, 2, out) == GameOverAction::Retry && out.empty());
    }

    // ---- StorySync message handling ---------------------------------------------------------------

    void TestStorySyncMessages()
    {
        Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
        Link link{host, guest};
        link.Connect();
        // Garbage is rejected and counted; non-story ids ignored.
        uint8_t junk[3] = {1, 2, 3};
        for (uint16_t t = 0x200; t <= 0x207; t++)
            host.story.OnMessage(t, junk, sizeof junk, link.now, host.out, host.apply);
        host.story.OnMessage(0x180, junk, sizeof junk, link.now, host.out, host.apply);
        CHECK(host.story.Stats().received == 8);
        CHECK(host.story.Stats().rejected == 3); // TriggerFired, PullRequest, SplitDirective (the barrier drops the rest)
        CHECK(host.out.empty());
        // The host ignores event pulls and releases (it is the coordinator).
        PullRequest p;
        p.serial = 1;
        p.room = 3;
        std::vector<uint8_t> b = Encode(p);
        host.story.OnMessage(0x205, b.data(), b.size(), link.now, host.out, host.apply);
        CHECK(host.apply.pulls.empty());
        // A guest gets no event pull without its event.
        guest.story.OnMessage(0x205, b.data(), b.size(), link.now, guest.out, guest.apply);
        CHECK(guest.apply.pulls.empty());
    }
    // replayActions = false: an Action trigger of the peer is not replayed on a playing PC (its door
    // or message would happen here too), but is on a spectating one; automatic ones still are.
    void TestTriggersNoActionReplay()
    {
        StoryConfig hc, gc;
        hc.self = Player::Host;
        gc.self = Player::Guest;
        gc.localCharacter = kBilly;
        hc.triggers.replayActions = gc.triggers.replayActions = false;
        StorySync h(hc), g(gc);
        Outbox ho, go;
        StoryApply ha, ga;
        h.SetConnected(true, ho, ha);
        g.SetConnected(true, go, ga);
        for (StorySync* p : {&h, &g})
        {
            p->SetRoom(Player::Host, 7, 0);
            p->SetRoom(Player::Guest, 7, 0);
        }
        ho.clear();
        CHECK(h.Triggers().OnLocalTrigger(7, 1, 31, 0, 0, ho) == TriggerDecision::RunAndBroadcast);
        CHECK(h.Triggers().OnLocalTrigger(7, 2, 6, 0, 0, ho) == TriggerDecision::RunAndBroadcast);
        CHECK(ho.size() == 2);
        for (auto& m : ho)
            g.OnMessage(m.type, m.payload.data(), m.payload.size(), 10, go, ga);
        CHECK(ga.replays.size() == 1 && ga.replays[0].index == 2);
        ga.Clear();
        // Passive (M15): a spectator doesn't replay the host's actions either: the host's examine
        // text and pickup screen (tr02 T6) opened there and waited for the spectator's key. It
        // follows through doors by the spectator warp; an event in the action plays directly.
        g.Triggers().SetPassive(true);
        ho.clear();
        CHECK(h.Triggers().OnLocalTrigger(7, 3, 31, 0, 2000, ho) == TriggerDecision::RunAndBroadcast);
        CHECK(h.Triggers().OnLocalTrigger(7, 6, 2, 0, 2000, ho) == TriggerDecision::RunAndBroadcast);
        CHECK(h.Triggers().OnLocalTrigger(7, 8, 8, 0x4B, 2000, ho) == TriggerDecision::RunAndBroadcast);
        for (auto& m : ho)
            g.OnMessage(m.type, m.payload.data(), m.payload.size(), 2010, go, ga);
        CHECK(ga.replays.empty());
        CHECK(ga.heard.size() == 3);
        for (const auto& h2 : ga.heard)
            CHECK(h2.result == RemoteTriggerResult::ActionNotReplayed);
        // Its automatic triggers still are (an event in them plays from the script).
        ga.Clear();
        ho.clear();
        CHECK(h.Triggers().OnLocalTrigger(7, 9, 25, 0, 4000, ho) == TriggerDecision::RunAndBroadcast);
        for (auto& m : ho)
            g.OnMessage(m.type, m.payload.data(), m.payload.size(), 4010, go, ga);
        CHECK(ga.replays.size() == 1 && ga.replays[0].index == 9);
    }

    // A spectating PC fires nothing itself (its controlled unit is a copy of the other player's
    // character), but runs Local triggers and replays the other player's.
    void TestTriggersPassive()
    {
        Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
        Link link{host, guest};
        link.Connect();
        link.SetRoom(host, 7);
        link.SetRoom(guest, 7);
        guest.story.Triggers().SetPassive(true);
        CHECK(guest.story.Triggers().OnLocalTrigger(7, 2, 6, 0, link.now, guest.out) == TriggerDecision::Suppress);
        CHECK(guest.story.Triggers().OnLocalTrigger(7, 3, 4, kSubjectControlled, link.now, guest.out) == TriggerDecision::Suppress);
        CHECK(guest.story.Triggers().OnLocalTrigger(7, 4, 1, 0, link.now, guest.out) == TriggerDecision::Suppress);
        CHECK(guest.story.Triggers().OnLocalTrigger(7, 0, 18, 0, link.now, guest.out) == TriggerDecision::RunLocal);
        CHECK(guest.out.empty());
        // The host's run of the same zone trigger is replayed once on the spectator.
        CHECK(host.story.Triggers().OnLocalTrigger(7, 2, 6, 0, link.now, host.out) == TriggerDecision::RunAndBroadcast);
        link.Run(100);
        CHECK(guest.replays.size() == 1 && guest.replayRuns == 1);
        CHECK(guest.out.empty());
        // An automatic trigger that restarts every frame is sent once per window.
        size_t sent = host.out.size();
        link.Run(1100);
        CHECK(host.story.Triggers().OnLocalTrigger(7, 5, 6, 0, link.now, host.out) == TriggerDecision::RunAndBroadcast);
        for (int f = 0; f < 30; f++)
            CHECK(host.story.Triggers().OnLocalTrigger(7, 5, 6, 0, link.now + f, host.out) == TriggerDecision::RunLocal);
        CHECK(host.out.size() == sent + 1);
        link.Run(1100);
        CHECK(host.story.Triggers().OnLocalTrigger(7, 5, 6, 0, link.now, host.out) == TriggerDecision::RunAndBroadcast);
        // Back in play: its own triggers again.
        guest.story.Triggers().SetPassive(false);
        link.Run(1100);
        CHECK(guest.story.Triggers().OnLocalTrigger(7, 4, 1, 0, link.now, guest.out) == TriggerDecision::RunAndBroadcast);
    }

    // The room's owner spectates (sh1d T9 in split 5: the host owned sh2a and spectated): the
    // playing player runs the room's automatic triggers.
    void TestTriggersRoomAutoOwnerSpectates()
    {
        Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
        Link link{host, guest};
        link.Connect();
        link.SetRoom(host, 78);
        link.SetRoom(guest, 78);
        CHECK(guest.story.Triggers().OnLocalTrigger(78, 9, 39, 0, link.now, guest.out) == TriggerDecision::Suppress);
        host.story.Triggers().SetPassive(true);
        guest.story.Triggers().SetPeerPassive(true);
        CHECK(host.story.Triggers().OnLocalTrigger(78, 9, 39, 0, link.now, host.out) == TriggerDecision::Suppress);
        CHECK(guest.story.Triggers().OnLocalTrigger(78, 9, 39, 0, link.now, guest.out) == TriggerDecision::RunAndBroadcast);
        link.Run(100);
        CHECK(host.replays.size() == 1 && host.replays[0].index == 9);
        // The fall's T1 (Billy's 5:00 run) is told apart from other flag triggers.
        CHECK(WaitsForRebeccaOut(11, 10, 0x11C));
        CHECK(!WaitsForRebeccaOut(11, 10, 0x11D) && !WaitsForRebeccaOut(11, 11, 0x11C) && !WaitsForRebeccaOut(6, 10, 0x11C));
    }
}

namespace
{
    void TestChoices()
    {
        ChoiceResult m{0, 3, 2};
        auto bytes = Encode(m);
        CHECK(bytes.size() == 8);
        ChoiceResult d;
        CHECK(Decode(bytes, d) && d.room == 0 && d.trigger == 3 && d.answer == 2);
        ChoiceResult bad{0, kNoTrigger, 1};
        CHECK(!Decode(Encode(bad), d));
        ChoiceResult badAnswer{0, 3, -1};
        CHECK(!Decode(Encode(badAnswer), d));

        ChoiceAuthority host(Player::Host), guest(Player::Guest);
        CHECK(host.Decides(true) && guest.Decides(true)); // not connected: each PC decides
        CHECK(guest.Decides(true, true, Player::Host));
        host.SetConnected(true);
        guest.SetConnected(true);
        // The PC that ran the trigger decides; a replay waits (either role).
        CHECK(host.Decides(false) && guest.Decides(false));
        CHECK(!host.Decides(true) && !guest.Decides(true));
        // An automatic trigger (tr00 T3, type 6) can run on both PCs as their own: the room owner
        // decides, replay or not; the other PC waits even for its own run.
        CHECK(host.Decides(false, true, Player::Host) && host.Decides(true, true, Player::Host));
        CHECK(!guest.Decides(false, true, Player::Host) && !guest.Decides(true, true, Player::Host));
        // A room only the guest is in: the guest decides its own automatic trigger.
        CHECK(guest.Decides(false, true, Player::Guest) && !host.Decides(true, true, Player::Guest));
        // Actions and Local triggers: the PC that ran it, as above.
        CHECK(guest.Decides(false, false, Player::Host) && !host.Decides(true, false, Player::Guest));
        Outbox out;
        host.OnLocalAnswer(0, 3, 2, out);
        CHECK(out.size() == 1 && out[0].type == static_cast<uint16_t>(StoryMessage::ChoiceResult));
        int32_t a = -1;
        {
            // The guest's own run is answered on the guest and sent; the host's replay takes it.
            Outbox gout;
            guest.OnLocalAnswer(7, 1, 1, gout);
            CHECK(gout.size() == 1);
            ChoiceResult gd;
            CHECK(Decode(gout[0].payload, gd));
            host.OnRemote(gd, 50);
            CHECK(host.TakeAnswer(7, 1, 60, a) && a == 1);
        }
        CHECK(!guest.TakeAnswer(0, 3, 100, a));
        CHECK(Decode(out[0].payload, d));
        guest.OnRemote(d, 100);
        CHECK(!guest.TakeAnswer(0, 4, 200, a));
        CHECK(guest.TakeAnswer(0, 3, 200, a) && a == 2);
        CHECK(!guest.TakeAnswer(0, 3, 300, a)); // taken once
        // Two answers in order (a cancelled choice asks again).
        guest.OnRemote(ChoiceResult{0, 3, 0}, 400);
        guest.OnRemote(ChoiceResult{0, 3, 1}, 410);
        CHECK(guest.TakeAnswer(0, 3, 500, a) && a == 0);
        CHECK(guest.TakeAnswer(0, 3, 500, a) && a == 1);
        // A rest of the run (after a directly played event at 450) drops the answers from before the event only.
        guest.OnRemote(ChoiceResult{0, 3, 1}, 440);
        guest.OnRemote(ChoiceResult{0, 4, 1}, 440);
        guest.OnRemote(ChoiceResult{0, 3, 0}, 460);
        CHECK(guest.DropBefore(0, 3, 450) == 1);
        CHECK(guest.TakeAnswer(0, 3, 500, a) && a == 0 && guest.TakeAnswer(0, 4, 500, a) && a == 1);
        // Old answers expire; the queue is bounded.
        guest.OnRemote(ChoiceResult{0, 3, 1}, 1000);
        CHECK(!guest.TakeAnswer(0, 3, 1000 + ChoiceAuthority::kAnswerTtlMs + 1, a));
        for (int i = 0; i < 40; i++)
            guest.OnRemote(ChoiceResult{0, 3, 1}, 2000);
        CHECK(guest.Pending() == ChoiceAuthority::kMaxAnswers);
        // A new start of the trigger on the other PC drops its older answers (a run this PC never replayed).
        guest.OnRemoteTrigger(0, 3);
        CHECK(guest.Pending() == 0);
        guest.OnRemote(ChoiceResult{0, 3, 1}, 2000);
        guest.OnRemote(ChoiceResult{0, 4, 1}, 2000);
        guest.OnRemoteTrigger(0, 3);
        CHECK(guest.Pending() == 1 && guest.TakeAnswer(0, 4, 2001, a));
        // A disconnect drops answers; disconnected, answers aren't stored.
        guest.OnRemote(ChoiceResult{0, 3, 1}, 2000);
        guest.SetConnected(false);
        CHECK(guest.Pending() == 0 && guest.Decides(true));
        guest.OnRemote(ChoiceResult{0, 3, 1}, 2000);
        CHECK(guest.Pending() == 0);

        // Through StorySync.
        StoryConfig hc, gc;
        hc.self = Player::Host;
        gc.self = Player::Guest;
        gc.localCharacter = kBilly;
        StorySync hs(hc), gs(gc);
        StoryApply apply;
        Outbox o2;
        hs.SetConnected(true, o2, apply);
        gs.SetConnected(true, o2, apply);
        Outbox o3;
        hs.Choices().OnLocalAnswer(10, 4, 2, o3);
        CHECK(o3.size() == 1);
        gs.OnMessage(o3[0].type, o3[0].payload.data(), o3[0].payload.size(), 50, o2, apply);
        CHECK(gs.Choices().TakeAnswer(10, 4, 60, a) && a == 2);
        // A stale answer, then the host starts the trigger again: the stale one is dropped.
        gs.OnMessage(o3[0].type, o3[0].payload.data(), o3[0].payload.size(), 70, o2, apply);
        CHECK(gs.Choices().Pending() == 1);
        TriggerFired tf{};
        tf.seq = 1;
        tf.room = 10;
        tf.index = 4;
        tf.type = 0;
        tf.cls = TriggerClass::RoomAuto;
        auto tb = Encode(tf);
        gs.OnMessage(static_cast<uint16_t>(StoryMessage::TriggerFired), tb.data(), tb.size(), 80, o2, apply);
        CHECK(gs.Choices().Pending() == 0);

        // ItemFetch (pl0c T4: the partner on the lift fetches item 76): the presser's PC asks, the other PC's player gets
        // the item screen and answers with a ChoiceResult that the presser's run takes.
        ItemFetch f{153, 4, 76, 1};
        auto fb = Encode(f);
        CHECK(fb.size() == 8);
        ItemFetch fd;
        CHECK(Decode(fb, fd) && fd.room == 153 && fd.trigger == 4 && fd.item == 76 && fd.count == 1);
        CHECK(!Decode(Encode(ItemFetch{153, kNoTrigger, 76, 1}), fd));
        CHECK(!Decode(Encode(ItemFetch{153, 4, 0, 1}), fd) && !Decode(Encode(ItemFetch{153, 4, 76, 0}), fd));
        CHECK(!Decode(Encode(ItemFetch{kNoRoom, 4, 76, 1}), fd) && !Decode(Encode(ItemFetch{153, 4, 300, 1}), fd));
        StoryApply fa;
        hs.OnMessage(static_cast<uint16_t>(StoryMessage::ItemFetch), fb.data(), fb.size(), 90, o2, fa);
        CHECK(fa.fetches.size() == 1 && fa.fetches[0].item == 76);
        Outbox fo;
        hs.Choices().OnLocalAnswer(153, 4, 1, fo); // the host's player took it
        gs.OnMessage(fo[0].type, fo[0].payload.data(), fo[0].payload.size(), 100, o2, apply);
        CHECK(gs.Choices().TakeAnswer(153, 4, 110, a) && a == 1);
        // Not connected: not applied.
        StorySync lone(hc);
        StoryApply la;
        lone.OnMessage(static_cast<uint16_t>(StoryMessage::ItemFetch), fb.data(), fb.size(), 90, o2, la);
        CHECK(la.fetches.empty());
    }
}

namespace
{
    void TestTriggerStreakAndPartnerOnly()
    {
        TriggerConfig cfg;
        cfg.self = Player::Host;
        TriggerAuthority host(cfg);
        host.SetConnected(true);
        host.SetRoom(Player::Host, 0);
        host.SetRoom(Player::Guest, 0);
        Outbox out;
        // tr00 T4 (type 11): only the AI partner: runs on neither PC while connected.
        CHECK(host.Classify(0, 4, 11, 0x71) == TriggerClass::PartnerOnly);
        CHECK(host.OnLocalTrigger(0, 4, 11, 0x71, 0, out) == TriggerDecision::Suppress);
        CHECK(out.empty());
        // Not connected: the AI partner is the partner, so it runs.
        TriggerAuthority solo(cfg);
        CHECK(solo.OnLocalTrigger(0, 4, 11, 0x71, 0, out) == TriggerDecision::RunLocal);
        // A trigger whose condition stays true (restarts every frame for 3 s): sent once.
        int sent = 0;
        for (uint32_t ms = 0; ms <= 3000; ms += 16)
            if (host.OnLocalTrigger(0, 3, 6, 0, 1000 + ms, out) == TriggerDecision::RunAndBroadcast)
                sent++;
        CHECK(sent == 1);
        // False for longer than the dedupe window, then true again: sent again.
        uint32_t t = RunFrames(host, 1000 + 3000, cfg.dedupeWindowMs + 10);
        CHECK(host.OnLocalTrigger(0, 3, 6, 0, t, out) == TriggerDecision::RunAndBroadcast);
    }

    // kBuiltInTriggerClasses is generated by tools/coop/trigger-audit (wiki Co-op "M6c trigger audit").
    void TestBuiltInTriggerClasses()
    {
        // One row per (room, trigger), and the generator only writes PartnerOnly and Local rows.
        size_t partnerOnly = 0, local = 0;
        for (size_t i = 0; i < std::size(kBuiltInTriggerClasses); i++)
        {
            CHECK(kBuiltInTriggerClasses[i].cls == TriggerClass::PartnerOnly || kBuiltInTriggerClasses[i].cls == TriggerClass::Local);
            CHECK(kBuiltInTriggerClasses[i].room < 175);
            (kBuiltInTriggerClasses[i].cls == TriggerClass::PartnerOnly ? partnerOnly : local)++;
            for (size_t j = i + 1; j < std::size(kBuiltInTriggerClasses); j++)
                CHECK(kBuiltInTriggerClasses[i].room != kBuiltInTriggerClasses[j].room || kBuiltInTriggerClasses[i].index != kBuiltInTriggerClasses[j].index);
        }
        CHECK(partnerOnly == 23); // 13 triggers (+ bgchange variant rooms)
        // With no session config (the story not on yet): the table, else by type and subject.
        CHECK(BuiltInTriggerClass(0, 4, 11, 0x71) == TriggerClass::PartnerOnly); // tr00 T4, the split 3 re-form
        CHECK(BuiltInTriggerClass(6, 8, 6, 0) == ClassifyTrigger(6, 0));
        CHECK(local == 118);      // 73 triggers (+ variants)
        TriggerAuthority ta;
        CHECK(ta.Classify(0, 4, 11, 0x71) == TriggerClass::PartnerOnly);
        CHECK(ta.Classify(42, 11, 4, 0x30000) == TriggerClass::PartnerOnly); // sh06 T11, T10's twin
        CHECK(ta.Classify(42, 10, 4, 0x20000) == TriggerClass::PlayerAuto);
        // EventProc 35 / 33+35 / 34 (pose the partner left in pl17 / sh1d / tr0a), with a local-flag
        // guard: bt04 T11 and T12 (one code block, one guard), sh00 T28 and its variant 77, dm03 T7,
        // pl01 T17 (type 35, Local by type), tr04 T4 and its variant 28.
        CHECK(ta.Classify(136, 11, 6, 0) == TriggerClass::PartnerOnly);
        CHECK(ta.Classify(136, 12, 6, 0) == TriggerClass::PartnerOnly);
        CHECK(ta.Classify(36, 28, 6, 0) == TriggerClass::PartnerOnly);
        CHECK(ta.Classify(77, 28, 6, 0) == TriggerClass::PartnerOnly);
        CHECK(ta.Classify(89, 7, 6, 0) == TriggerClass::PartnerOnly);
        CHECK(ta.Classify(142, 17, 35, 0) == TriggerClass::PartnerOnly);
        CHECK(ta.Classify(4, 4, 6, 0) == TriggerClass::PartnerOnly);
        CHECK(ta.Classify(28, 4, 6, 0) == TriggerClass::PartnerOnly);
        // Local: partner-subject zones that only set a room local flag (bt02 T16..T19 and the variant
        // rooms 138..140, pl0b T9, pl13 T15), the sh/dm T3 thunder (EventProc 19), scene_disp_on on
        // type 41 (ch02 T3, pl0e T4), sh0e T28 (EventProc 39, statues from synced flags).
        CHECK(ta.Classify(134, 16, 4, kSubjectPartner) == TriggerClass::Local);
        CHECK(ta.Classify(134, 17, 5, kSubjectPartner) == TriggerClass::Local);
        CHECK(ta.Classify(140, 19, 5, kSubjectPartner) == TriggerClass::Local);
        CHECK(ta.Classify(152, 9, 4, kSubjectPartner) == TriggerClass::Local);
        CHECK(ta.Classify(160, 15, 5, kSubjectPartner) == TriggerClass::Local);
        CHECK(ta.Classify(36, 3, 11, 0) == TriggerClass::Local);
        CHECK(ta.Classify(86, 3, 11, 0) == TriggerClass::Local);
        CHECK(ta.Classify(101, 3, 41, 0) == TriggerClass::Local);
        CHECK(ta.Classify(155, 4, 41, 0) == TriggerClass::Local);
        // Type 41 scene setups (open items day): pl0b T8 / pl13 T11 (the turning wall, the lift, door flag 408 per PC),
        // ch05 T15 (obj_rotate, all four variants), ch0a T9 (BGM flags).
        CHECK(ta.Classify(152, 8, 41, 0) == TriggerClass::Local);
        CHECK(ta.Classify(160, 11, 41, 0) == TriggerClass::Local);
        CHECK(ta.Classify(122, 15, 41, 0) == TriggerClass::Local);
        CHECK(ta.Classify(109, 9, 41, 0) == TriggerClass::Local);
        CHECK(ta.Classify(50, 28, 11, 0) == TriggerClass::Local);
        // Object triggers: tr08's powered sliding door (T9 start, T17 open, T10 close; tr15 21, tr22 34),
        // each PC animates its own (16 Dec 2026). The examine of the same door (T12, "no power") is an Action.
        for (uint16_t room : {uint16_t{8}, uint16_t{21}, uint16_t{34}})
            for (uint8_t t : {uint8_t{9}, uint8_t{10}, uint8_t{17}})
                CHECK(ta.Classify(room, t, t == 9 ? 26 : t == 10 ? 27 : 14, 0xFFFFFFFF) == TriggerClass::Local);
        CHECK(ta.Classify(21, 12, 2, 0) == TriggerClass::Action);
        // Live bgchange flags: tr11 T3's power (92 -> tr15), the join's 64; not dm02 T5's 192 (no
        // CheckBgChange in it), nor flags that select no variant.
        CHECK(LiveBgChangeFlag(92) && LiveBgChangeFlag(64) && LiveBgChangeFlag(178) && LiveBgChangeFlag(129));
        CHECK(!LiveBgChangeFlag(192) && !LiveBgChangeFlag(247) && !LiveBgChangeFlag(253) && !LiveBgChangeFlag(103) && !LiveBgChangeFlag(88) &&
              !LiveBgChangeFlag(242) && !LiveBgChangeFlag(282));
        // Partner-subject zones that set a story flag stay RoomAuto (one writer of a synced flag; both
        // PCs would fight over it every frame): pl0d T7/T8 (flag 269), sh0e T12/T13 (flag 147). sh06 T11
        // (PlayerDamage 0x30000) is T10's twin on the partner: PartnerOnly (16 Dec 2026).
        CHECK(ta.Classify(154, 7, 4, kSubjectPartner) == TriggerClass::RoomAuto);
        CHECK(ta.Classify(154, 8, 5, kSubjectPartner) == TriggerClass::RoomAuto);
        CHECK(ta.Classify(50, 12, 4, kSubjectPartner) == TriggerClass::RoomAuto);
        CHECK(ta.Classify(50, 13, 5, kSubjectPartner) == TriggerClass::RoomAuto);
        // Triggers that also move or pose the partner but have other effects keep their type's class:
        // tr00 T3 (type 6: Demo_Start, flags), tr08 T11 (type 6: Demo 2, PlayerEquip 0x30000),
        // tr0f T5 (type 12: Billy joins).
        CHECK(ta.Classify(0, 3, 6, 0) == TriggerClass::PlayerAuto);
        CHECK(ta.Classify(8, 11, 6, 0) == TriggerClass::PlayerAuto);
        CHECK(ta.Classify(15, 5, 12, 0) == TriggerClass::RoomAuto);
        // The same index in another room isn't affected.
        CHECK(ta.Classify(1, 4, 11, 0x71) == TriggerClass::RoomAuto);
        CHECK(ta.Classify(135, 16, 4, kSubjectPartner) == TriggerClass::RoomAuto);
        // TriggerConfig::overrides come first.
        TriggerConfig cfg;
        cfg.overrides.push_back({0, 4, TriggerClass::RoomAuto});
        TriggerAuthority overridden(cfg);
        CHECK(overridden.Classify(0, 4, 11, 0x71) == TriggerClass::RoomAuto);
    }

    // The new built-in classes in the authority: a Local row runs on the non-owner and isn't sent; a
    // PartnerOnly row runs on neither PC while connected and on the solo PC.
    void TestBuiltInTriggerDecisions()
    {
        TriggerConfig cfg;
        cfg.self = Player::Guest;
        TriggerAuthority guest(cfg);
        guest.SetConnected(true);
        guest.SetRoom(Player::Host, 134); // both in bt02: the host owns it
        guest.SetRoom(Player::Guest, 134);
        Outbox out;
        // bt02 T16: the host's character stands on the lift zone. Before, the guest (non-owner)
        // suppressed it and never set its local flag 0.
        for (uint32_t ms = 0; ms < 2000; ms += 16)
            CHECK(guest.OnLocalTrigger(134, 16, 4, kSubjectPartner, ms, out) == TriggerDecision::RunLocal);
        // sh00 T3 thunder and ch02 T3 scene_disp_on, in a room the host owns.
        guest.SetRoom(Player::Host, 36);
        guest.SetRoom(Player::Guest, 36);
        CHECK(guest.OnLocalTrigger(36, 3, 11, 0, 3000, out) == TriggerDecision::RunLocal);
        guest.SetRoom(Player::Host, 101);
        guest.SetRoom(Player::Guest, 101);
        CHECK(guest.OnLocalTrigger(101, 3, 41, 0, 3100, out) == TriggerDecision::RunLocal);
        // Spectating: Local still runs.
        guest.SetPassive(true);
        CHECK(guest.OnLocalTrigger(101, 3, 41, 0, 3200, out) == TriggerDecision::RunLocal);
        guest.SetPassive(false);
        CHECK(out.empty());
        // bt04 T11 (type 6, EventProc 35): suppressed while connected, even on the PC it's about.
        guest.SetRoom(Player::Host, 0);
        guest.SetRoom(Player::Guest, 136);
        CHECK(guest.OnLocalTrigger(136, 11, 6, 0, 4000, out) == TriggerDecision::Suppress);
        CHECK(out.empty());
        guest.SetConnected(false);
        CHECK(guest.OnLocalTrigger(136, 11, 6, 0, 5000, out) == TriggerDecision::RunLocal);
        // pl0d T7 (flag 269) stays with the owner: the guest owns pl0d only when alone there.
        guest.SetConnected(true);
        guest.SetRoom(Player::Host, 154);
        guest.SetRoom(Player::Guest, 154);
        CHECK(guest.OnLocalTrigger(154, 7, 4, kSubjectPartner, 6000, out) == TriggerDecision::Suppress);
        guest.SetRoom(Player::Host, 0);
        CHECK(guest.OnLocalTrigger(154, 7, 4, kSubjectPartner, 8000, out) == TriggerDecision::RunAndBroadcast);
    }

    // ---- TimeAttack timer (M8) ----------------------------------------------------------------------

    void TestTimerFormats()
    {
        char text[24];
        FormatTimerTicks(9000.0f, text, sizeof(text));
        CHECK(std::strcmp(text, "5:00.0") == 0);
        FormatTimerTicks(8999.5f, text, sizeof(text)); // was "4:60.0"
        CHECK(std::strcmp(text, "5:00.0") == 0);
        FormatTimerTicks(6300.0f, text, sizeof(text));
        CHECK(std::strcmp(text, "3:30.0") == 0);
        FormatTimerTicks(1797.0f, text, sizeof(text)); // 59.9 s
        CHECK(std::strcmp(text, "0:59.9") == 0);
        FormatTimerTicks(0.3f, text, sizeof(text));
        CHECK(std::strcmp(text, "0:00.0") == 0);
        FormatTimerTicks(-1.0f, text, sizeof(text));
        CHECK(std::strcmp(text, "stopped") == 0);
        TimerState s;
        s.seq = 5;
        s.ackOp = 2;
        s.ticks = 6123.5f;
        s.flags = kTimerRunning | kTimerTicking;
        s.mode = 1;
        s.hostMs = 0xDEADBEEF;
        TimerState sb;
        CHECK(RoundTrip(s, sb, 20));
        CHECK(sb.seq == 5 && sb.ackOp == 2 && sb.ticks == 6123.5f && sb.Running() && sb.Ticking() && !sb.Expired() && sb.mode == 1);
        CHECK(sb.hostMs == 0xDEADBEEF);
        TimerState stopped;
        stopped.seq = 1;
        stopped.flags = kTimerExpired;
        CHECK(RoundTrip(stopped, sb, 20) && !sb.Running() && sb.Expired() && sb.ticks < 0);
        TimerState bad = s;
        bad.seq = 0;
        CHECK(Rejects(bad));
        bad = s;
        bad.flags = 0x08;
        CHECK(Rejects(bad));
        bad = s;
        bad.ticks = std::numeric_limits<float>::quiet_NaN();
        CHECK(Rejects(bad));
        bad.ticks = std::numeric_limits<float>::infinity();
        CHECK(Rejects(bad));
        bad.ticks = kTimerMaxTicks + 1.0f;
        CHECK(Rejects(bad));
        bad.ticks = -1.0f; // running, but stopped ticks
        CHECK(Rejects(bad));
        bad = stopped;
        bad.ticks = 10.0f; // stopped, but ticks left
        CHECK(Rejects(bad));
        bad = stopped;
        bad.flags = kTimerTicking; // a stopped timer doesn't tick
        CHECK(Rejects(bad));

        TimerOp op;
        op.seq = 3;
        op.kind = TimerOpKind::Start;
        op.ticks = 6300;
        op.mode = 0;
        TimerOp ob;
        CHECK(RoundTrip(op, ob, 12) && ob.seq == 3 && ob.kind == TimerOpKind::Start && ob.ticks == 6300);
        TimerOp end;
        end.seq = 4;
        end.kind = TimerOpKind::End;
        CHECK(RoundTrip(end, ob, 12) && ob.kind == TimerOpKind::End);
        TimerOp b = op;
        b.seq = 0;
        CHECK(Rejects(b));
        b = op;
        b.ticks = 0;
        CHECK(Rejects(b));
        b.ticks = -5;
        CHECK(Rejects(b));
        b.ticks = static_cast<int32_t>(kTimerMaxTicks) + 1;
        CHECK(Rejects(b));
        b = op;
        b.kind = static_cast<TimerOpKind>(3);
        CHECK(Rejects(b));
        b.kind = static_cast<TimerOpKind>(0);
        CHECK(Rejects(b));
        b = end;
        b.ticks = 1;
        CHECK(Rejects(b));
        b = end;
        b.mode = 1;
        CHECK(Rejects(b));
    }

    // Two PCs' game timers and TimerSync, frame by frame, over an ordered link with latency. Each
    // game counts its timer down like 0x5653C0 (30 ticks a second, -1 when it runs out) unless paused
    // (a menu, a room without a cond-18 trigger); the guest's running out is swallowed like the glue
    // does (put back to the floor) and counted.
    struct TimerSim
    {
        TimerSync host{Player::Host}, guest{Player::Guest};
        float h = -1.0f, g = -1.0f;
        uint8_t hm = 0, gm = 0;
        bool hostTicks = true, guestTicks = true;
        uint32_t now = 1000;
        uint32_t latency = 40;
        uint32_t guestRanOut = 0, hostRanOut = 0;
        uint32_t jitter = 0; // extra delay, 0..jitter ms, per message (still in order)
        uint32_t rng = 12345;
        // Reliable-channel head-of-line blocking: every holdEvery-th message to the guest is resent
        // holdMs later, and the ones after it wait behind it (delivery stays in order).
        uint32_t holdEvery = 0, holdMs = 0, sentToGuest = 0, heldUntil = 0;
        struct InFlight
        {
            uint32_t at;
            bool toGuest;
            sync::OutMessage m;
        };
        std::deque<InFlight> wire;

        TimerSim()
        {
            host.SetConnected(true);
            guest.SetConnected(true);
            guest.SetLatencyMs(latency);
        }
        static void Count(float& t, bool ticks, uint32_t& ranOut)
        {
            if (!ticks || t < 0.0f)
                return;
            t -= 30.0f * 0.016f;
            if (t <= 0.0f)
            {
                t = -1.0f;
                ranOut++;
            }
        }
        void Send(Outbox& out, bool toGuest)
        {
            for (auto& m : out)
            {
                rng = rng * 1103515245u + 12345u;
                uint32_t extra = jitter != 0 ? (rng >> 16) % (jitter + 1) : 0;
                uint32_t at = now + latency + extra;
                if (toGuest && holdEvery != 0)
                {
                    if (++sentToGuest % holdEvery == 0)
                        heldUntil = at + holdMs;
                    if (static_cast<int32_t>(heldUntil - at) > 0)
                        at = heldUntil;
                }
                wire.push_back({at, toGuest, m});
            }
            out.clear();
        }
        void Frame()
        {
            now += 16;
            Outbox out;
            while (!wire.empty() && wire.front().at <= now)
            {
                InFlight f = wire.front();
                wire.pop_front();
                if (f.toGuest)
                {
                    TimerState s;
                    CHECK(f.m.type == 0x209 && Decode(f.m.payload, s));
                    guest.OnState(s, now);
                }
                else
                {
                    TimerOp op;
                    CHECK(f.m.type == 0x20A && Decode(f.m.payload, op));
                    TimerWrite w = host.OnOp(op, h, hm);
                    if (w.write)
                    {
                        h = w.ticks;
                        hm = w.mode;
                    }
                }
            }
            Count(h, hostTicks, hostRanOut);
            host.HostStep(now, h, hm, out);
            Send(out, true);
            uint32_t before = guestRanOut;
            Count(g, guestTicks, guestRanOut);
            if (guestRanOut != before)
                g = TimerSync::kFloorTicks; // the glue's cond-18 hook: swallowed
            TimerWrite w = guest.GuestStep(now, g, gm);
            if (w.write)
            {
                g = w.ticks;
                gm = w.mode;
            }
        }
        void Run(uint32_t ms)
        {
            for (uint32_t t = 0; t < ms; t += 16)
                Frame();
        }
        // The worst difference while running for `ms`, in seconds.
        float RunMaxDiff(uint32_t ms)
        {
            float worst = 0;
            for (uint32_t t = 0; t < ms; t += 16)
            {
                Frame();
                float d = std::fabs(h - g) / kTimerTicksPerSecond;
                worst = std::max(worst, d);
            }
            return worst;
        }
    };

    // M12's leftover: the guest's timer stood ~1 frame above the host's in game (Timer-Offset 0.93-0.95 frames). A
    // state sent in a host frame is taken in at the start of a guest frame up to a frame later, which the half round
    // trip doesn't hold. Here with no transport delay: each state is taken in one 16 ms frame after it was made.
    void TestTimerFrameLag()
    {
        for (uint32_t lag : {0u, 16u})
        {
            TimerSim s;
            s.latency = 0;
            s.guest.SetLatencyMs(0);
            s.guest.SetFrameLagMs(lag);
            s.h = 6300.0f;
            s.Run(4000);
            double sum = 0;
            int n = 0;
            for (int i = 0; i < 125; i++)
            {
                s.Frame();
                sum += s.g - s.h;
                n++;
            }
            double mean = sum / n; // ticks, + the guest's above
            if (lag == 0)
                CHECK(mean > 0.4 && mean < 0.6); // one frame (0.48 ticks) above: the bias seen in game
            else
                CHECK(std::fabs(mean) < 0.1);
        }
    }

    void TestTimerSync()    {
        {
            // M13: 200 ms each way and a reliable channel at 10% loss: one state in ten is resent
            // ~450 ms later and the next ones wait behind it. Aged by their arrival those states
            // looked up to 15 ticks fresh and snapped the guest (9 snaps in 30 s in game); aged by
            // the host's clock, nothing snaps and the gap stays small.
            TimerSim s;
            s.latency = 200;
            s.jitter = 20;
            s.holdEvery = 10;
            s.holdMs = 450;
            s.guest.SetLatencyMs(s.latency + 10);
            s.h = 6300.0f;
            s.Run(3000);
            uint32_t snaps = s.guest.GetStats().snaps;
            CHECK(s.RunMaxDiff(30000) < 0.1f);
            CHECK(s.guest.GetStats().snaps == snaps);
            CHECK(s.guest.GetStats().lateStates > 10);
            // Stalls of 1.5 s (resend backoff): seen in game as 19 snaps in 30 s and gaps up to 1 s,
            // the guess frozen at kMaxExtrapolateMs. The guest counts on by itself meanwhile.
            s.holdEvery = 25;
            s.holdMs = 1500;
            s.Run(3000);
            snaps = s.guest.GetStats().snaps;
            CHECK(s.RunMaxDiff(30000) < 0.1f);
            CHECK(s.guest.GetStats().snaps == snaps);
            CHECK(s.guest.GetStats().staleFrames > 100);
        }
        {
            // M12: the guest's own TimeAttack replay started 4 ticks (0.13 s) after the host's, inside
            // the snap band (M11 kept that offset for the whole timer). The slew takes it to ~0 with
            // no snap, and holds it there with jittery delivery.
            TimerSim s;
            s.latency = 20;
            s.jitter = 30;
            s.guest.SetLatencyMs(s.latency);
            s.h = 6300.0f;
            s.Run(200);
            s.g = s.h + 4.0f; // the replay's own start, later: shows more
            uint32_t snaps = s.guest.GetStats().snaps;
            s.Run(3000);
            float d = (s.g - s.h) / kTimerTicksPerSecond;
            CHECK(std::fabs(d) < 0.03f);
            CHECK(s.guest.GetStats().snaps == snaps);
            CHECK(s.RunMaxDiff(10000) < 0.05f);
            CHECK(s.guest.GetStats().snaps == snaps);
            // The other way (the guest ahead), and the guest in a menu (counting there itself).
            s.g = s.h - 3.0f;
            s.Run(3000);
            CHECK(std::fabs(s.g - s.h) / kTimerTicksPerSecond < 0.03f);
            CHECK(s.guest.GetStats().snaps == snaps);
            // The host's timer stands still (a load there): no slew toward a moving guess; the snap
            // still puts the guest back.
            s.hostTicks = false;
            s.Run(1500);
            CHECK(std::fabs(s.g - s.h) <= TimerSync::kSnapTicks + 1.0f);
            s.hostTicks = true;
            s.Run(3000);
            CHECK(std::fabs(s.g - s.h) / kTimerTicksPerSecond < 0.03f);
        }
        {
            // The host's script starts the brake timer (TimeAttack 6300, 0).
            TimerSim s;
            s.Run(100);
            CHECK(s.wire.empty() && s.h < 0 && s.g < 0);
            CHECK(s.host.GetStats().sent == 1); // the stopped state on connect, once
            s.h = 6300.0f;
            s.Run(200);
            CHECK(s.g > 6000.0f && s.gm == 0);
            CHECK(s.RunMaxDiff(5000) < 0.25f);
            // About 5 states a second while it runs.
            CHECK(s.host.GetStats().sent > 20 && s.host.GetStats().sent < 35);
            // The guest opens a menu (its timer pauses): it still shows the host's.
            s.guestTicks = false;
            CHECK(s.RunMaxDiff(3000) < 0.25f);
            s.guestTicks = true;
            // The host's timer pauses (a menu there): the guest's follows within a state.
            s.hostTicks = false;
            s.Run(400);
            CHECK(s.RunMaxDiff(2000) < 0.25f);
            s.hostTicks = true;
            CHECK(s.RunMaxDiff(1000) < 0.25f);
            // The host's TimeAttackEnd: the guest's stops within the latency and a frame.
            s.h = -1.0f;
            s.Run(16);
            CHECK(s.g >= 0);
            s.Run(s.latency + 32);
            CHECK(s.g < 0);
            CHECK(s.guestRanOut == 0 && s.hostRanOut == 0);
        }
        {
            // Running out: only the host's timer does; the guest's stops when the host's state says so.
            TimerSim s;
            s.latency = 80;
            s.guest.SetLatencyMs(s.latency);
            s.h = 90.0f; // 3 s
            s.Run(2900);
            CHECK(s.g >= TimerSync::kFloorTicks && s.hostRanOut == 0);
            s.Run(1000);
            CHECK(s.hostRanOut == 1 && s.h < 0);
            CHECK(s.g < 0 && s.guestRanOut == 0);
            CHECK(s.guest.LastState().Expired());
            // The guest whose own timer is ahead (a long room load on the host) never runs out either.
            TimerSim t;
            t.h = 60.0f;
            t.Run(200);
            t.hostTicks = false;
            t.Run(5000);
            CHECK(t.guestRanOut == 0 && t.h > 50.0f && t.g >= t.h - TimerSync::kSnapTicks - 1.0f);
        }
        {
            // The guest's own script ends the timer (the guest solved the panel): stopped here at
            // once, and a running state already on its way doesn't start it again.
            TimerSim s;
            s.h = 6300.0f;
            s.Run(1000);
            Outbox out;
            s.g = -1.0f; // the op ran here
            s.guest.OnLocalOp(TimerOpKind::End, 0, 0, s.now, out);
            CHECK(out.size() == 1 && out[0].type == 0x20A);
            s.Send(out, false);
            CHECK(s.guest.OpPending());
            for (int i = 0; i < 10; i++)
            {
                s.Frame();
                CHECK(s.g < 0);
            }
            CHECK(s.h < 0 && !s.guest.OpPending());
            s.Run(500);
            CHECK(s.g < 0 && s.h < 0);
            // ... and starts it (TimeAttack 9000, 1): the host starts its own the same way.
            s.g = 9000.0f;
            s.gm = 1;
            s.guest.OnLocalOp(TimerOpKind::Start, 9000, 1, s.now, out);
            s.Send(out, false);
            s.Run(300);
            CHECK(s.h > 8900.0f && s.hm == 1);
            CHECK(s.RunMaxDiff(2000) < 0.25f && s.gm == 1);
            // A start while the host's runs changes nothing there (as the op).
            float before = s.h;
            s.guest.OnLocalOp(TimerOpKind::Start, 100, 0, s.now, out);
            s.Send(out, false);
            s.Run(300);
            CHECK(s.h < before && s.h > before - 30.0f);
            CHECK(s.RunMaxDiff(1000) < 0.25f);
        }
        {
            // The host applies each op once (seq), and the guest drops an old or repeated state.
            TimerSync host(Player::Host), guest(Player::Guest);
            host.SetConnected(true);
            guest.SetConnected(true);
            TimerOp end;
            end.seq = 1;
            end.kind = TimerOpKind::End;
            CHECK(host.OnOp(end, 500.0f, 0).write);
            CHECK(!host.OnOp(end, 500.0f, 0).write);
            TimerOp start;
            start.seq = 2;
            start.kind = TimerOpKind::Start;
            start.ticks = 6300;
            CHECK(!host.OnOp(start, 10.0f, 0).write); // running: as the op, nothing
            start.seq = 3;
            TimerWrite w = host.OnOp(start, -1.0f, 0);
            CHECK(w.write && w.ticks == 6300.0f);
            TimerState s2;
            s2.seq = 2;
            s2.ticks = 100.0f;
            s2.flags = kTimerRunning;
            guest.OnState(s2, 0);
            TimerState s1 = s2;
            s1.seq = 1;
            s1.ticks = 5000.0f;
            guest.OnState(s1, 10);
            CHECK(guest.LastState().ticks == 100.0f);
            // Disconnected: nothing is sent or written.
            guest.SetConnected(false);
            CHECK(!guest.Follows() && !guest.GuestStep(20, 1.0f, 0).write);
            host.SetConnected(false);
            Outbox out;
            host.HostStep(30, 100.0f, 0, out);
            CHECK(out.empty());
            // The ack never comes (the host lost it): the guest follows the host again after kAckWaitMs.
            TimerSim sim;
            sim.h = 3000.0f;
            sim.Run(500);
            sim.guest.OnLocalOp(TimerOpKind::End, 0, 0, sim.now, out); // never sent
            out.clear();
            sim.g = -1.0f;
            sim.Run(1000);
            CHECK(sim.g < 0);
            sim.Run(TimerSync::kAckWaitMs);
            CHECK(sim.g > 0 && std::fabs(sim.g - sim.h) < 10.0f);
        }
        {
            // A replayed TimeAttack runs on the guest a moment before the host's "started" state
            // arrives: the older stopped state doesn't stop it in between; the host's then corrects it.
            TimerSim s;
            s.latency = 150;
            s.guest.SetLatencyMs(s.latency);
            s.Run(500);
            s.h = 6300.0f; // the host's run
            s.Run(32);
            s.g = 6300.0f; // the replay, 32 ms later
            s.guest.OnLocalReplayOp(s.now);
            for (int i = 0; i < 30; i++)
            {
                s.Frame();
                CHECK(s.g > 0);
            }
            CHECK(s.RunMaxDiff(2000) < 0.25f);
            // A replayed TimeAttackEnd: stays stopped though running states are still in flight.
            s.h = -1.0f;
            s.Run(16);
            s.g = -1.0f;
            s.guest.OnLocalReplayOp(s.now);
            for (int i = 0; i < 30; i++)
            {
                s.Frame();
                CHECK(s.g < 0);
            }
            // Without the grace, a host state that says stopped stops a timer the guest's game started.
            s.g = 500.0f;
            s.Run(TimerSync::kReplayGraceMs);
            CHECK(s.g < 0);
        }
        {
            // The host's menu: counted by the glue (CountInMenu), never to 0 there.
            CHECK(TimerSync::CountInMenu(100.0f, 0.5f) == 99.5f);
            CHECK(TimerSync::CountInMenu(-1.0f, 0.5f) == -1.0f);
            CHECK(TimerSync::CountInMenu(0.3f, 0.5f) == TimerSync::kMenuFloorTicks);
            CHECK(TimerSync::CountInMenu(TimerSync::kMenuFloorTicks, 0.5f) == TimerSync::kMenuFloorTicks);
            CHECK(TimerSync::CountInMenu(100.0f, 0.0f) == 100.0f);
            CHECK(TimerSync::CountInMenu(100.0f, -1.0f) == 100.0f);
            CHECK(TimerSync::CountInMenu(100.0f, std::numeric_limits<float>::quiet_NaN()) == 100.0f);
            CHECK(TimerSync::CountInMenu(100.0f, std::numeric_limits<float>::infinity()) == 100.0f);
            // The guest's menu: counted down to kFloorTicks (it never runs out), so the host's state
            // finds it within kSnapTicks and doesn't snap it.
            CHECK(TimerSync::CountInMenu(100.0f, 0.5f, TimerSync::kFloorTicks) == 99.5f);
            CHECK(TimerSync::CountInMenu(3.2f, 0.5f, TimerSync::kFloorTicks) == TimerSync::kFloorTicks);
            CHECK(TimerSync::CountInMenu(TimerSync::kFloorTicks, 0.5f, TimerSync::kFloorTicks) == TimerSync::kFloorTicks);
            {
                TimerSync h(Player::Host), g(Player::Guest);
                h.SetConnected(true);
                g.SetConnected(true);
                float hostTicks = 9000.0f, guestTicks = 9000.0f;
                uint32_t snaps = 0;
                for (uint32_t ms = 0; ms <= 5000; ms += 33)
                {
                    Outbox o;
                    h.HostStep(ms, hostTicks, 0, o);
                    for (auto& m : o)
                    {
                        TimerState st;
                        if (m.type == 0x209 && Decode(m.payload, st))
                            g.OnState(st, ms);
                    }
                    // The guest is in a menu the whole time: no cond 18, the glue counts.
                    guestTicks = TimerSync::CountInMenu(guestTicks, 1.0f, TimerSync::kFloorTicks);
                    TimerWrite w = g.GuestStep(ms, guestTicks, 0);
                    if (w.write)
                        guestTicks = w.ticks; // a snap, or (M12) a slew step inside the band
                    hostTicks -= 1.0f;
                }
                snaps = g.GetStats().snaps;
                CHECK(snaps <= 1); // at most the first state
                // The slew keeps it within its dead band of the host's (hostTicks has gone one step on).
                CHECK(std::fabs(guestTicks - (hostTicks + 1.0f)) < 0.5f);
            }
        }
        {
            // A guest that connects with its own timer running (the host's is stopped) stops it.
            TimerSim s;
            s.g = 4000.0f;
            s.Run(200);
            CHECK(s.g < 0);
        }
        {
            // StorySync: TimerState only on the guest, TimerOp only on the host.
            Peer host(Player::Host, kRebecca), guest(Player::Guest, kBilly);
            Link link{host, guest};
            link.Connect();
            TimerState st;
            st.seq = 1;
            st.ticks = 300.0f;
            st.flags = kTimerRunning;
            std::vector<uint8_t> b = Encode(st);
            uint32_t rej = host.story.Stats().rejected;
            host.story.OnMessage(0x209, b.data(), b.size(), link.now, host.out, host.apply);
            CHECK(host.story.Stats().rejected == rej + 1);
            guest.story.OnMessage(0x209, b.data(), b.size(), link.now, guest.out, guest.apply);
            CHECK(guest.story.Timer().HaveState() && guest.story.Timer().LastState().ticks == 300.0f);
            TimerOp op;
            op.seq = 1;
            op.kind = TimerOpKind::End;
            b = Encode(op);
            rej = guest.story.Stats().rejected;
            guest.story.OnMessage(0x20A, b.data(), b.size(), link.now, guest.out, guest.apply);
            CHECK(guest.story.Stats().rejected == rej + 1 && guest.apply.timerOps.empty());
            host.story.OnMessage(0x20A, b.data(), b.size(), link.now, host.out, host.apply);
            CHECK(host.apply.timerOps.size() == 1 && host.apply.timerOps[0].kind == TimerOpKind::End);
        }
    }
}

namespace
{
    // pl0d T7/T8 and sh0e T12/T13 (M8): evaluated for either character on the room's owner.
    void TestEitherCharacterZones()
    {
        CHECK(EitherCharacterZone(50, 12) && EitherCharacterZone(50, 13) && EitherCharacterZone(154, 7) && EitherCharacterZone(154, 8));
        CHECK(EitherCharacterZone(85, 12) && EitherCharacterZone(168, 8));
        CHECK(!EitherCharacterZone(50, 10) && !EitherCharacterZone(154, 6) && !EitherCharacterZone(134, 16)); // bt02 T16: Local
        // Every row is a type 4/5 partner trigger the audit left RoomAuto (the owner writes the flag).
        TriggerAuthority t;
        for (const ZoneTrigger& z : kEitherCharacterZones)
            CHECK(t.Classify(z.room, z.index, z.index % 2 == (z.room == 50 || (z.room >= 82 && z.room <= 85) ? 0 : 1) ? 4 : 5, kSubjectPartner) ==
                  TriggerClass::RoomAuto);
        // Type 4 (FlagSet n, 1): either player inside.
        CHECK(EitherCharacterCondition(4, true, false, false));
        CHECK(EitherCharacterCondition(4, false, true, false)); // the host on the lift, the guest examines
        CHECK(!EitherCharacterCondition(4, false, false, true));
        // Type 5 (FlagSet n, 0): this player in the room outside, and the other not inside.
        CHECK(EitherCharacterCondition(5, false, false, true));
        CHECK(!EitherCharacterCondition(5, true, false, true));
        CHECK(!EitherCharacterCondition(5, false, true, false));
        // So the pair never says both at once.
        for (int m = 0; m < 4; m++)
        {
            bool p = (m & 1) != 0, c = (m & 2) != 0;
            CHECK(!(EitherCharacterCondition(4, p, c, !c) && EitherCharacterCondition(5, p, c, !c)));
        }
    }

    // RunsInProgress (0x20B) and the guest's ReloadedRuns: pl18 T2's Movie 34 (its first event) is not
    // played again by the guest's reloaded run; a later event of the run, or another trigger, is.
    void TestReloadedRuns()
    {
        RunsInProgress m;
        m.runs.push_back({rooms::pl18, 2, 1, kNoPc, 0x8B}); // in a subroutine: no jump, the events are skipped
        m.runs.push_back({rooms::sh1d, 15, 0, 0x40, kNoPc});
        RunsInProgress back;
        CHECK(RoundTrip(m, back, 25) && back.runs.size() == 2 && back.runs[0].room == rooms::pl18 && back.runs[0].trigger == 2 &&
              back.runs[0].events == 1 && back.runs[0].pc == kNoPc && back.runs[0].lastEventPc == 0x8B && back.runs[1].pc == 0x40);
        RunsInProgress none;
        CHECK(RoundTrip(none, back, 1) && back.runs.empty());
        RunsInProgress bad = m;
        bad.runs[0].trigger = kNoTrigger;
        CHECK(Rejects(bad));
        bad = m;
        bad.runs[0].room = kRoomCount;
        CHECK(Rejects(bad));
        bad.runs.assign(kMaxRunsInProgress + 1, RunInProgress{rooms::pl18, 2, 1});
        CHECK(Rejects(bad));

        ReloadedRuns r;
        ReloadedRuns::Jump j;
        CHECK(r.Empty() && !r.Skip(rooms::pl18, 2, 1, 0));
        r.Set(m, 1000);
        CHECK(!r.TakeJump(rooms::pl18, 2, 0x8B, 0, 1050, j)); // the host's thread was in a subroutine
        CHECK(!r.Empty());                            // the run with 0 events is dropped, pl18 T2 stays
        CHECK(!r.Skip(rooms::sh1d, 15, 1, 1100));     // no events of it shown
        CHECK(!r.Skip(rooms::pl18, 3, 1, 1100));      // another trigger
        CHECK(!r.Skip(rooms::pl18, 2, 0, 1100));      // ordinal not known
        CHECK(r.Skip(rooms::pl18, 2, 1, 1200));       // Movie 34: shown by the host's run
        CHECK(r.Empty() && !r.Skip(rooms::pl18, 2, 1, 1300)); // its last shown event: the next run plays it
        // pl18 T2 as in game: the host's thread waits at EventProcWait 23 (0xBF), Movie 34 (0x8B) counted.
        RunsInProgress leech;
        leech.runs.push_back({rooms::pl18, 2, 1, 0xBF, 0x8B});
        r.Set(leech, 2000);
        CHECK(!r.TakeJump(rooms::pl18, 2, 0x8B, 1, 2100, j)); // this run in a subroutine: no jump
        CHECK(r.TakeJump(rooms::pl18, 2, 0x8B, 0, 2100, j) && j.pc == 0xBF && j.events == 1 && j.countedAt == -1 && r.Empty());
        // The host's thread held at an event op it counted (a movie playing): the jump lands on it, and it is skipped there.
        RunsInProgress playing;
        playing.runs.push_back({rooms::pl0f, 4, 2, 0x120, 0x120});
        r.Set(playing, 3000);
        CHECK(!r.TakeJump(rooms::pl0f, 4, 0x120, 0, 3100, j));             // already there: nothing to jump over
        r.Set(playing, 3000);
        CHECK(r.TakeJump(rooms::pl0f, 4, 0x80, 0, 3100, j) && j.pc == 0x120 && j.events == 2 && j.countedAt == 0x120 && !r.Empty());
        CHECK(r.Skip(rooms::pl0f, 4, 2, 3200) && r.Empty());
        RunsInProgress two;
        two.runs.push_back({rooms::pl0f, 4, 2, kNoPc, kNoPc});
        r.Set(two, 5000);
        CHECK(r.Skip(rooms::pl0f, 4, 1, 5100) && !r.Skip(rooms::pl0f, 4, 3, 5100) && r.Skip(rooms::pl0f, 4, 2, 5100) && r.Empty());
        r.Set(two, 5000);
        CHECK(!r.Skip(rooms::pl0f, 4, 1, 5000 + ReloadedRuns::kMemoryMs + 1) && r.Empty()); // too long after the record
        r.Set(two, 9000);
        r.Set(none, 9100); // the next record had none
        CHECK(r.Empty());
    }
}

// Alone (the session down), a player whose character waits or spectates in a split plays the other one.
void TestSoloCharacter()
{
    using namespace flags;
    auto solo = [](uint8_t local, std::initializer_list<uint16_t> set) {
        std::vector<uint16_t> on(set);
        SplitPolicy sp(local == kBilly ? Player::Guest : Player::Host, local);
        sp.FromFlags([&](uint16_t f) { return std::find(on.begin(), on.end(), f) != on.end(); });
        return sp.SoloCharacter();
    };
    // No split: each plays its own.
    CHECK(solo(kRebecca, {kPartnerJoined}) == kRebecca && solo(kBilly, {kPartnerJoined}) == kBilly);
    // Before Billy joins: the Billy player goes on with Rebecca.
    CHECK(solo(kBilly, {}) == kRebecca && solo(kRebecca, {}) == kRebecca);
    // The train brake: flag 109 picks the runner (0 Rebecca, 1 Billy); the waiting one's player takes the runner.
    CHECK(solo(kRebecca, {kPartnerJoined, kBrakeStarted, kBrakeRunner}) == kBilly);
    CHECK(solo(kBilly, {kPartnerJoined, kBrakeStarted, kBrakeRunner}) == kBilly);
    CHECK(solo(kBilly, {kPartnerJoined, kBrakeStarted}) == kRebecca && solo(kRebecca, {kPartnerJoined, kBrakeStarted}) == kRebecca);
    // The card used: both play again.
    CHECK(solo(kRebecca, {kPartnerJoined, kBrakeStarted, kBrakeRunner, kCardUsed}) == kRebecca);
    // Spectate splits: the Centurion cage and the trapdoor (Rebecca out), the cable car (Billy out).
    CHECK(solo(kRebecca, {kPartnerJoined, kCaged}) == kBilly && solo(kBilly, {kPartnerJoined, kCaged}) == kBilly);
    CHECK(solo(kRebecca, {kPartnerJoined, kTrapdoor}) == kBilly);
    CHECK(solo(kBilly, {kPartnerJoined, kCableCar}) == kRebecca && solo(kBilly, {kPartnerJoined, kCableCar, kReunion}) == kBilly);
}

// The host's refresh of a running timer goes on the unreliable channel (M13: a lost TimerState held the
// reliable stream, and every story message behind it); a start, a stop and an op's ack stay reliable. The
// guest takes a refresh that overtook the reliable start and ignores the start when it comes.
void TestTimerRefreshUnreliable()
{
    TimerSync host(Player::Host), guest(Player::Guest);
    host.SetConnected(true);
    guest.SetConnected(true);
    Outbox out;
    host.HostStep(0, -1.0f, 0, out); // the first state (stopped)
    CHECK(out.size() == 1 && !out[0].unreliable);
    out.clear();
    host.HostStep(100, 6300.0f, 0, out); // started
    CHECK(out.size() == 1 && !out[0].unreliable);
    TimerState start;
    CHECK(Decode(out[0].payload, start) && start.Running());
    out.clear();
    host.HostStep(150, 6298.0f, 0, out); // inside the interval: nothing
    CHECK(out.empty());
    host.HostStep(300, 6294.0f, 0, out); // the refresh
    CHECK(out.size() == 1 && out[0].unreliable);
    TimerState refresh;
    CHECK(Decode(out[0].payload, refresh) && refresh.Running() && refresh.Ticking() && refresh.seq > start.seq);
    out.clear();
    guest.OnState(refresh, 500);
    guest.OnState(start, 900); // the reliable start, late behind a resend
    CHECK(guest.LastState().seq == refresh.seq && guest.LastState().ticks == 6294.0f);
    TimerOp op;
    op.seq = 1;
    op.kind = TimerOpKind::End;
    CHECK(host.OnOp(op, 6290.0f, 0).write); // the guest's TimeAttackEnd: the next state acks it
    host.HostStep(320, 6290.0f, 0, out);
    CHECK(out.size() == 1 && !out[0].unreliable);
    out.clear();
    host.HostStep(340, -1.0f, 0, out); // stopped
    CHECK(out.size() == 1 && !out[0].unreliable);
    out.clear();
    host.HostStep(1000, -1.0f, 0, out); // stopped: no refresh
    CHECK(out.empty());
}

// Room objects moved by this PC's own Action run (object_mirror.h): the first change goes out at once, an animation
// at most every kObjectIntervalMs, its last state a frame after the last step; an unchanged state isn't sent. The
// state round-trips, and StorySync hands a received one to the glue.
void TestObjectMirror()
{
    ObjectMirror m;
    Outbox out;
    ObjectState s;
    s.room = 103; // ch04
    s.type = 112;
    s.id = 75;
    s.pos[1] = -10.0f;
    s.quat[3] = 1.0f;
    m.OnLocalChange(s);
    CHECK(m.Update(1000, out) == 1); // the first step at once
    ObjectState got;
    CHECK(out.size() == 1 && !out[0].unreliable && Decode(out[0].payload, got) && got.SameState(s));
    out.clear();
    int sent = 0;
    for (uint32_t t = 1016; t <= 1016 + 16 * 30; t += 16) // 30 more frames of steps
    {
        s.pos[1] -= 2.6f;
        m.OnLocalChange(s);
        sent += m.Update(t, out);
    }
    CHECK(sent >= 4 && sent <= 5); // ~480 ms at one every 100 ms
    out.clear();
    CHECK(m.Update(1016 + 16 * 31, out) == 1); // the frame after the last step: the end state
    CHECK(Decode(out[0].payload, got) && got.SameState(s));
    out.clear();
    CHECK(m.Update(1016 + 16 * 32, out) == 0);
    m.OnLocalChange(s); // an op that left it as it was (ObjVisibleType on a visible object)
    CHECK(m.Update(1600, out) == 0);
    ObjectState other = s; // another object in the same frame goes out too
    other.id = 76;
    other.flags = kObjectHidden;
    m.OnLocalChange(other);
    CHECK(m.Update(1616, out) == 1 && Decode(out[0].payload, got) && got.id == 76 && got.flags == kObjectHidden);
    out.clear();
    CHECK(m.Update(9000, out) == 0 && m.Size() == 0); // at rest: forgotten

    // pl01 T7: the presser's run lets the other player's character off its lift: the same place without the carry goes out.
    ObjectState lift = s;
    lift.id = 86;
    lift.flags = kObjectCarriesOther;
    m.OnLocalChange(lift);
    CHECK(m.Update(10000, out) == 1 && Decode(out[0].payload, got) && got.flags == kObjectCarriesOther);
    out.clear();
    lift.flags = 0;
    m.OnLocalChange(lift);
    CHECK(m.Update(10200, out) == 1 && Decode(out[0].payload, got) && got.flags == 0 && got.SameState(lift));
    out.clear();

    std::vector<uint8_t> bad = Encode(s);
    bad[5] = 0x80; // an unknown flag
    CHECK(!Decode(bad, got));
    bad = Encode(s);
    bad[0] = 0xFF; // no such room
    bad[1] = 0x7F;
    CHECK(!Decode(bad, got));

    StoryConfig cfg;
    StorySync story(cfg);
    StoryApply apply;
    story.SetConnected(true, out, apply);
    out.clear();
    apply.Clear();
    std::vector<uint8_t> bytes = Encode(s);
    story.OnMessage(static_cast<uint16_t>(StoryMessage::ObjectState), bytes.data(), bytes.size(), 0, out, apply);
    CHECK(apply.objects.size() == 1 && apply.objects[0].SameState(s));
}

// A crate both players push (16 Dec 2026, follow-ups): the pusher's own crate never takes the other's states, and
// the host's crate wins when both stop.
// Script ops for the walk tests: 0x01 a 2-byte op, jmp / je / gosub 4 bytes (U2 target), exit / ret 2,
// 0xE3 Demo_Start 4. Anything else is unknown (size 0).
int32_t TestOpSize(const uint8_t* script, int32_t pc)
{
    switch ((static_cast<unsigned>(script[pc]) << 8) | script[pc + 1])
    {
    case 0x01: case kOpExit: case kOpRet: return 2;
    case kOpJmp: case kOpJe: case kOpGosub: case 0xE3: return 4;
    default: return 0;
    }
}

struct TestScript
{
    std::vector<uint8_t> b = std::vector<uint8_t>(0x80, 0xFF);
    void Op(int32_t pc, unsigned op) { b[pc] = static_cast<uint8_t>(op >> 8); b[pc + 1] = static_cast<uint8_t>(op); }
    void Op(int32_t pc, unsigned op, int32_t arg) { Op(pc, op); b[pc + 2] = static_cast<uint8_t>(arg >> 8); b[pc + 3] = static_cast<uint8_t>(arg); }
};

// A tail's caller frame (script_walk.h, StartDirectTail): the gosub that leads to the played op.
void TestScriptCallerGosub()
{
    // tr0f T6's layout (second PC acceptance, 16 Dec 2026): T0 (GameOver) at the start, the
    // subroutine with the demo, then the trigger's entry, which reaches the gosub through jumps.
    TestScript t;
    t.Op(0x00, 0x01); t.Op(0x02, kOpExit);                                   // T0
    t.Op(0x10, 0x01); t.Op(0x12, kOpJmp, 0x18); t.Op(0x16, 0x01);            // L_0010
    t.Op(0x18, 0xE3, 26); t.Op(0x1C, 0x01); t.Op(0x1E, kOpRet);
    t.Op(0x30, 0x01); t.Op(0x32, kOpJe, 0x3A); t.Op(0x36, kOpJmp, 0x3E);   // entry
    t.Op(0x3A, kOpGosub, 0x10); t.Op(0x3E, kOpExit);
    int32_t sub = 0;
    CHECK(ScriptReaches(t.b.data(), 0x10, 0x18, TestOpSize));
    CHECK(!ScriptReaches(t.b.data(), 0x30, 0x18, TestOpSize)); // the entry gets there only through the gosub
    CHECK(ScriptCallerGosub(t.b.data(), 0x30, 0x18, sub, TestOpSize) == 0x3A && sub == 0x10);
    CHECK(ScriptGosubs(t.b.data(), 0x30, TestOpSize) == std::vector<int32_t>{0x3A});
    // The gosub itself is in the trigger's body: no outer frame.
    CHECK(ScriptCallerGosub(t.b.data(), 0x30, 0x3A, sub, TestOpSize) == -1);

    // The subroutine after the entry (tr00 T2's layout): found as before.
    TestScript u;
    u.Op(0x00, 0x01); u.Op(0x02, kOpGosub, 0x10); u.Op(0x06, kOpExit);
    u.Op(0x10, 0x01); u.Op(0x12, 0xE3, 19); u.Op(0x16, kOpRet);
    CHECK(ScriptCallerGosub(u.b.data(), 0x00, 0x12, sub, TestOpSize) == 0x02 && sub == 0x10);

    // Two levels (sh0e T10's shape), the outer subroutine before the entry: the inner gosub first,
    // then the one that leads to it.
    TestScript v;
    v.Op(0x10, 0x01); v.Op(0x12, 0xE3, 31); v.Op(0x16, kOpRet);              // L_0010 (inner)
    v.Op(0x20, 0x01); v.Op(0x22, kOpGosub, 0x10); v.Op(0x26, kOpRet);         // L_0020 (outer)
    v.Op(0x40, kOpGosub, 0x20); v.Op(0x44, kOpExit);                         // entry
    CHECK(ScriptGosubs(v.b.data(), 0x40, TestOpSize) == (std::vector<int32_t>{0x22, 0x40}));
    CHECK(ScriptCallerGosub(v.b.data(), 0x40, 0x12, sub, TestOpSize) == 0x22 && sub == 0x10);
    CHECK(ScriptCallerGosub(v.b.data(), 0x40, 0x22, sub, TestOpSize) == 0x40 && sub == 0x20);
    CHECK(ScriptCallerGosub(v.b.data(), 0x40, 0x40, sub, TestOpSize) == -1);

    // The op in the trigger's own code: no frame.
    TestScript w;
    w.Op(0x00, 0x01); w.Op(0x02, 0xE3, 4); w.Op(0x06, kOpExit);
    CHECK(ScriptCallerGosub(w.b.data(), 0x00, 0x02, sub, TestOpSize) == -1 && sub == -1);
}

// The co-op clock (clock.h) counts from the process's first reading, so a 0 deadline is in the past
// and a 0 "since" is long ago, whatever the PC's uptime.
void TestCoopClock()
{
    const uint64_t uptime38Days = 3306339859ull; // ted-inspiron, 16 Dec 2026
    // The old clock, the uptime cut to 32 bits: a 0 deadline read as in the future.
    CHECK(static_cast<int32_t>(0u - static_cast<uint32_t>(uptime38Days)) > 0);
    uint32_t start = ClockMs(uptime38Days, uptime38Days);
    CHECK(start == kClockStartMs && start != 0);
    for (uint64_t later : {0ull, 1000ull, 3600000ull, 21ull * 86400000ull})
    {
        uint32_t now = ClockMs(uptime38Days + later, uptime38Days);
        uint32_t zeroDeadline = 0;
        CHECK(static_cast<int32_t>(zeroDeadline - now) < 0); // not in the future
        CHECK(now - 0u >= kClockStartMs);                     // "never" is long ago
        CHECK(now - start == static_cast<uint32_t>(later));
    }
}
// The host's roles directive waits on the guest while the guest's own copy of that trigger runs
// and hasn't reached the op (story_sync.h, HoldDirective): the TraceOn of Billy's join (tr0f T6)
// on a guest at ~5 fps, second PC acceptance (16 Dec 2026).
void TestDirectiveWaitsForLocalCopy()
{
    auto noFlags = [](uint16_t) { return false; };
    const float pos[3] = {};
    for (int scenario = 0; scenario < 4; scenario++)
    {
        // 0: the guest's copy runs TraceOn after the directive came; 1: its copy ends without it;
        // 2: its copy never gets there (the hold ends after 3 s); 3: its copy ran TraceOn first (60 fps).
        bool guestRuns = true;
        StoryConfig hc;
        hc.self = Player::Host;
        hc.localCharacter = kRebecca;
        StoryConfig gc;
        gc.self = Player::Guest;
        gc.localCharacter = kBilly;
        gc.triggerRunning = [&guestRuns](uint16_t room, uint8_t trigger) { return guestRuns && room == rooms::tr0f && trigger == 6; };
        StorySync host(hc), guest(gc);
        Outbox ho, go;
        StoryApply ha, ga;
        host.Splits().FromFlags(noFlags); // PreJoin: Billy spectates
        guest.Splits().FromFlags(noFlags);
        host.SetConnected(true, ho, ha);
        guest.SetConnected(true, go, ga);
        uint32_t now = 0x10000000;
        auto deliver = [&]
        {
            for (sync::OutMessage& m : ho)
                guest.OnMessage(m.type, m.payload.data(), m.payload.size(), now, go, ga);
            ho.clear();
        };
        deliver(); // the host's state on connect: not held (no op)
        guest.Update(now, go, ga);
        ga.Clear();
        CHECK(guest.Splits().LocalSpectating());
        if (scenario == 3)
        {
            guest.Splits().OnLocalOp(rooms::tr0f, 6, SplitOp::SubMove, noFlags, pos, 0, go);
            guest.OnLocalSplitOp(rooms::tr0f, 6, SplitOp::SubMove, now);
            guest.Splits().OnLocalOp(rooms::tr0f, 6, SplitOp::TraceOn, noFlags, pos, 0, go);
            guest.OnLocalSplitOp(rooms::tr0f, 6, SplitOp::TraceOn, now);
            CHECK(!guest.Splits().LocalSpectating());
        }
        // The host runs SubMove and TraceOn in tr0f T6: the TraceOn directive goes to the guest.
        host.Splits().OnLocalOp(rooms::tr0f, 6, SplitOp::SubMove, noFlags, pos, 0, ho);
        host.Splits().OnLocalOp(rooms::tr0f, 6, SplitOp::TraceOn, noFlags, pos, 0, ho);
        CHECK(!host.Splits().LocalSpectating() && host.Splits().RoleOf(kBilly) == Role::Play);
        now += 100;
        deliver();
        guest.Update(now, go, ga);
        if (scenario == 3)
        {
            CHECK(guest.HeldDirectives() == 0 && ga.heldDirectives.empty());
            CHECK(!guest.Splits().LocalSpectating());
            continue;
        }
        CHECK(ga.heldDirectives.size() == 1 && ga.directives.empty());
        CHECK(guest.Splits().LocalSpectating()); // still the spectator: its own SubMove comes first
        ga.Clear();
        now += 200;
        guest.Update(now, go, ga);
        CHECK(guest.HeldDirectives() == 1 && guest.Splits().LocalSpectating());
        if (scenario == 0)
        {
            SplitOutcome o = guest.Splits().OnLocalOp(rooms::tr0f, 6, SplitOp::SubMove, noFlags, pos, 0, go);
            guest.OnLocalSplitOp(rooms::tr0f, 6, SplitOp::SubMove, now);
            CHECK(o.action == CoopAction::PullOther && !o.pulled); // the host is in no other room here
            CHECK(guest.Splits().LocalSpectating() && guest.HeldDirectives() == 1);
            o = guest.Splits().OnLocalOp(rooms::tr0f, 6, SplitOp::TraceOn, noFlags, pos, 0, go);
            guest.OnLocalSplitOp(rooms::tr0f, 6, SplitOp::TraceOn, now);
            CHECK(o.rolesChanged && !guest.Splits().LocalSpectating());
            now += 16;
            guest.Update(now, go, ga);
            CHECK(guest.HeldDirectives() == 0 && ga.directives.empty()); // the same roles: nothing more to do
        }
        else if (scenario == 1)
        {
            guestRuns = false;
            now += 16;
            guest.Update(now, go, ga);
            CHECK(guest.HeldDirectives() == 0 && ga.directives.size() == 1 && !guest.Splits().LocalSpectating());
        }
        else
        {
            now += 2500;
            guest.Update(now, go, ga);
            CHECK(guest.HeldDirectives() == 1);
            now += 400;
            guest.Update(now, go, ga);
            CHECK(guest.HeldDirectives() == 0 && ga.directives.size() == 1 && !guest.Splits().LocalSpectating());
        }
    }
}
void TestPushArbiter()
{
    ObjectState crate;
    crate.room = 73;
    crate.type = 112;
    crate.id = 3;
    ObjectState other = crate;
    other.id = 4;

    PushArbiter guest;
    guest.SetRole(false);
    CHECK(guest.Accept(crate, 1000)); // not pushing: the host's states apply
    guest.SetLocal(&crate, 1000);
    CHECK(!guest.Accept(crate, 1016) && guest.Accept(other, 1016)); // pushing: that crate's wait, others apply
    guest.SetLocal(nullptr, 1100);
    CHECK(guest.Accept(crate, 1116)); // the guest has no grace
    ObjectState key;
    CHECK(!guest.ResendDue(5000, key));

    PushArbiter host;
    host.SetRole(true);
    host.SetLocal(&crate, 1000);
    CHECK(!host.Accept(crate, 1016));
    host.SetLocal(nullptr, 1100);
    CHECK(!host.Accept(crate, 1200) && host.Accept(other, 1200)); // the grace
    CHECK(!host.ResendDue(1500, key));
    CHECK(host.ResendDue(1100 + kPushGraceMs, key) && key.SameObject(crate)); // refused some: its own state again
    CHECK(!host.ResendDue(3000, key)); // once
    CHECK(host.Accept(crate, 3000));

    PushArbiter alone; // a push the other player never answered: nothing to send again
    alone.SetRole(true);
    alone.SetLocal(&crate, 1000);
    alone.SetLocal(nullptr, 1100);
    CHECK(!alone.ResendDue(5000, key));

    // The resend goes out though the other PC was already sent that state.
    ObjectMirror m;
    Outbox out;
    crate.pos[0] = 409.8f;
    m.OnLocalChange(crate);
    CHECK(m.Update(1000, out) == 1);
    m.OnLocalChange(crate);
    CHECK(m.Update(1100, out) == 0);
    m.OnLocalChange(crate, true);
    CHECK(m.Update(1200, out) == 1);
    crate.flags = kObjectPushed; // the flag of a pushed crate (sent again to a player who comes into the room)
    ObjectState got;
    CHECK(Decode(Encode(crate), got) && got.SameState(crate));
}

// Open items day (16 Dec 2026): a StorySync made anew on one PC while the other's goes on, on the same connection (the
// guest's Quit to title and rejoin; an F5 Resync restarts only the guest's story). Its StoryRestart, the first thing it
// sends, makes the other PC forget the old one's seqs. Before, the host dropped the new guest's first TriggerFired,
// SplitDirective and TimerOp as duplicates (a lost TimeAttackEnd ran the host's timer out: a game over on both), and a
// guest the new host's TimerStates. who: 0 the guest restarts, 1 the host, 2 both at once, 3 the guest twice in a row
// (two markers arrive).
void TestStoryRestart(int who)
{
    StoryConfig hc, gc;
    hc.self = Player::Host;
    hc.localCharacter = kRebecca;
    gc.self = Player::Guest;
    gc.localCharacter = kBilly;
    std::unique_ptr<StorySync> h, g;
    Outbox ho, go;
    StoryApply ha, ga;
    uint32_t now = 1000;
    uint32_t guestDirectiveSeq = 0; // the guest's directives are made by hand here (its SplitPolicy sends them from an op)
    auto start = [&](std::unique_ptr<StorySync>& s, const StoryConfig& c, Outbox& o, StoryApply& a) {
        s = std::make_unique<StorySync>(c);
        s->SetRoom(Player::Host, 7, now);
        s->SetRoom(Player::Guest, 7, now);
        size_t before = o.size();
        s->SetConnected(true, o, a);
        CHECK(o.size() > before && o[before].type == static_cast<uint16_t>(StoryMessage::Restart)); // before anything else
        if (c.self == Player::Guest)
            guestDirectiveSeq = 0;
    };
    auto deliver = [&](Outbox& from, StorySync& to, Outbox& toOut, StoryApply& a) {
        Outbox msgs = std::move(from);
        from.clear();
        for (auto& m : msgs)
            to.OnMessage(m.type, m.payload.data(), m.payload.size(), now, toOut, a);
    };
    start(h, hc, ho, ha);
    start(g, gc, go, ga);
    deliver(ho, *g, go, ga);
    deliver(go, *h, ho, ha);
    deliver(ho, *g, go, ga);

    uint8_t next = 20;
    // One of each from the guest (a zone trigger, a directive, a TimeAttackEnd) and a timer state from the host.
    auto round = [&]() {
        now += 3000; // past the dedupe window
        ha.Clear();
        ga.Clear();
        CHECK(g->Triggers().OnLocalTrigger(7, next++, 6, 0, now, go) == TriggerDecision::RunAndBroadcast);
        SplitDirective d;
        d.seq = ++guestDirectiveSeq;
        d.phase = DirectivePhase::State;
        Post(go, StoryMessage::SplitDirective, d);
        g->Timer().OnLocalOp(TimerOpKind::End, 0, 0, now, go);
        h->Timer().HostStep(now, 900.0f, 0, ho);
        uint32_t states = g->Timer().GetStats().received;
        deliver(go, *h, ho, ha);
        deliver(ho, *g, go, ga);
        bool replay = ha.replays.size() == 1;
        bool directive = ha.directives.size() == 1;
        bool op = ha.timerOps.size() == 1 && h->Timer().OnOp(ha.timerOps[0], 900.0f, 0).write; // the timer stops
        bool state = g->Timer().GetStats().received == states + 1;
        CHECK(replay);
        CHECK(directive);
        CHECK(op);
        CHECK(state);
        return replay && directive && op && state;
    };
    for (int i = 0; i < 3; i++)
        round();

    if (who == 0 || who == 2 || who == 3)
        start(g, gc, go, ga);
    if (who == 1 || who == 2)
        start(h, hc, ho, ha);
    if (who == 3)
        start(g, gc, go, ga); // the first one's marker is still on its way: two arrive
    uint32_t restarts = h->Stats().restartsReceived + g->Stats().restartsReceived;
    deliver(go, *h, ho, ha);
    deliver(ho, *g, go, ga);
    deliver(go, *h, ho, ha);
    CHECK(h->Stats().restartsReceived + g->Stats().restartsReceived >= restarts + (who == 2 ? 2u : who == 3 ? 2u : 1u));
    bool ok = true;
    for (int i = 0; i < 3; i++)
        ok = round() && ok;
    std::printf("story restart %d: %s (restarts received: host %u, guest %u)\n", who, ok ? "every stream goes on" : "FAILED",
                h->Stats().restartsReceived, g->Stats().restartsReceived);

    // The marker's format: 4 bytes.
    StoryRestart r;
    auto bytes = Encode(r);
    CHECK(bytes.size() == 4 && Decode(bytes, r));
    bytes.pop_back();
    CHECK(!Decode(bytes, r));
}

// pose_pending.h: sh1d's winch (16 Dec 2026 session, item 16). The rest of Billy's T8 on the Rebecca PC skips
// PlayerEventStart 4 and sets flag 185 at once; T17's EventProc 10 must count Billy as holding (motion 0x73) until his
// PC's states show the pose, then follow them (letting go drops the cage).
void TestPendingPose()
{
    CHECK(PoseMotion(1) == 0x71 && PoseMotion(4) == 0x73 && PoseMotion(8) == 0x78 && PoseMotion(6) == 0 && PoseMotion(0) == 0);
    const uint16_t sh1d = 65, sh2a = 69;
    PendingPose p;
    // No note: only the other player's latest state counts.
    CHECK(!p.Plays(0x73, true, sh1d, 0x0209, 1000));
    CHECK(p.Plays(0x73, true, sh1d, 0x0173, 1000)); // the bank doesn't matter
    CHECK(!p.Plays(0x73, false, sh1d, 0x0173, 1000)); // not in this room
    CHECK(!p.Plays(0x73, true, sh1d, 0xFFFF, 1000)); // no state
    // The skipped pose: held while the states still show the motion from before it (the race that dropped the cage).
    p.Note(1, PoseMotion(4), sh1d, 2000);
    CHECK(p.Active());
    CHECK(p.Plays(0x73, true, sh1d, 0x0209, 2000));
    CHECK(p.Plays(0x73, true, sh1d, 0x0209, 2600));
    CHECK(!p.Plays(0x71, true, sh1d, 0x0209, 2600)); // another pose's motion
    CHECK(!p.Plays(0x73, true, sh2a, 0x0209, 2600)); // asked about another room
    // The pose arrives: confirmed, and from then on the states decide (Billy lets go: the cage drops).
    CHECK(p.Plays(0x73, true, sh1d, 0x0173, 2650));
    CHECK(!p.Active());
    CHECK(!p.Plays(0x73, true, sh1d, 0x0203, 9000));
    // The pose never arrives: the note runs out after kTimeoutMs.
    p.Note(1, 0x73, sh1d, 10000);
    CHECK(p.Plays(0x73, true, sh1d, 0x0209, 10000 + PendingPose::kTimeoutMs - 1));
    CHECK(!p.Plays(0x73, true, sh1d, 0x0209, 10000 + PendingPose::kTimeoutMs));
    CHECK(!p.Active());
    // The other player leaves the room: the note ends.
    p.Note(1, 0x73, sh1d, 20000);
    CHECK(!p.Plays(0x73, false, sh1d, 0x0209, 20100));
    CHECK(!p.Active());
    CHECK(!p.Plays(0x73, true, sh1d, 0x0209, 20200));
    // Across the clock's wrap.
    p.Note(1, 0x73, sh1d, 0xFFFFFF00u);
    CHECK(p.Plays(0x73, true, sh1d, 0x0209, 0x100));
    CHECK(!p.Plays(0x73, true, sh1d, 0x0209, 0xFFFFFF00u + PendingPose::kTimeoutMs));
    // A note of no pose (PlayerEventStart 6: the valve job) holds nothing.
    p.Note(1, PoseMotion(6), sh1d, 30000);
    CHECK(!p.Active());
}

int main()
{
    for (int who = 0; who < 4; who++)
        TestStoryRestart(who);
    TestObjectMirror();
    TestPushArbiter();
    TestSoloCharacter();
    TestTimerRefreshUnreliable();
    TestTimerFrameLag();
    TestReloadedRuns();
    TestEitherCharacterZones();
    TestTriggerStreakAndPartnerOnly();
    TestBuiltInTriggerClasses();
    TestBuiltInTriggerDecisions();
    TestChoices();
    TestTriggersPassive();
    TestTriggersRoomAutoOwnerSpectates();
    TestTriggersNoActionReplay();
    TestFormats();
    TestClassify();
    TestTriggers();
    TestBarrierBothInRoom();
    TestBarrierCrossingProposals();
    TestBarrierCharacterBranches();
    TestBarrierEndWatch();
    TestBarrierPull();
    TestBarrierPlayingElsewhere();
    TestBarrierGuestProposal();
    TestBarrierReadyAcrossWrap();
    TestBarrierSkip();
    TestBarrierSoloSkip();
    TestBarrierTimeouts();
    TestBarrierDisconnect();
    TestBarrierTwoRooms();
    TestReplayQueue();
    TestTriggerKeepReplay();
    TestTriggerWindowHoldsInCutscene();
    TestTriggerWindowStall();
    TestBarrierWaitsForDoorLoad();
    TestBarrierDirectWaitsForLoad();
    TestSplitTable();
    TestSplitPolicy();
    TestTogetherDoors();
    TestTogetherEvents();
    TestGameOver();
    TestStorySyncMessages();
    TestTimerFormats();
    TestTimerSync();
    TestScriptCallerGosub();
    TestCoopClock();
    TestDirectiveWaitsForLocalCopy();
    TestPendingPose();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("coop_story_test: all passed\n");
    return 0;
}
