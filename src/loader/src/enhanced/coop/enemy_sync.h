#pragma once

// Co-op enemies and combat: the sync logic (issue #139, milestone M5). Pure C++: the glue reads
// enemy units into EnemyState (the collector callback), writes puppet targets back, and calls the
// game's damage functions for the hits this returns. Nothing here touches game memory.
//
// One owner per room runs the AI (RoomOwnership of room_sync.h: the host owns a room both players
// are in). The owner samples its enemies ~20 Hz and sends them as EnemyRoomBatch (unreliable,
// split into parts) while the other player is in the room; the other PC plays them back as
// puppets, 100 ms behind, interpolated. Hits are routed to the owner (EnemyHit) and enemy attacks
// on the other player to that player's PC (PlayerHit, Grab). When a room changes owner, the old
// owner sends EnemyHandoff and the new owner takes the units over from it (Takeover).
//
// Glue, per frame (wiki Co-op-Network, "Enemy and combat sync (design)"):
//
//   EnemySync es({.self = Player::Host, .localCharacter = kRebecca});
//   es.SetCollector([](uint16_t room, std::vector<EnemyState>& out) { /* read live units */ });
//   // room changes (both players; the same calls SyncSession gets):
//   es.SetRoom(Player::Host, room, now, out, apply);
//   // every frame:
//   for (msg : received) if (IsEnemyMessage(msg.type)) es.OnMessage(msg.type, data, size, now, apply, out);
//   es.Update(now, out, apply);
//   apply: takeovers first (write states, ChooseTakeoverAction -> setAction, clear the puppet
//          flag), then enemyHits (+0x8C with the shooter's puppet), playerHits (+0x88 on the local
//          unit), grabs, deaths, shots, rosterChanged (CompareRoster), playerDied, gameOver.
//   for each enemy unit in the local room, in the routine hook: if (es.IsPuppet(id))
//          es.Sample(id, now, target) -> Drive: write it; Dying: copy once and run the routine;
//          Unknown: hold.
//   send out.reliable with SendReliable, out.unreliable with SendUnreliable.

#include "combat_format.h"
#include "enemy_format.h"
#include "room_sync.h"
#include "sync_format.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <vector>

namespace enhanced::coop::enemy
{
    using sync::Player;

    // ---- Hit routing ------------------------------------------------------------------------------

    // Who a unit is, as the damage hooks see it.
    enum class Actor : uint8_t
    {
        LocalPlayer, // this PC's controlled character (or its projectile)
        Puppet,      // the other player's character on this PC (or its projectile)
        Other,       // anything else: an enemy, an explosion with no player behind it
    };

    enum class HitRoute : uint8_t
    {
        ApplyLocal,   // let the game apply it
        SendToOwner,  // drop it here; send EnemyHit to the enemy's room owner
        SendToTarget, // drop it here; send PlayerHit / Grab to the target player's PC
        Drop,         // drop it here; nothing to send (the other PC decides it)
    };

    inline const char* HitRouteName(HitRoute r)
    {
        switch (r)
        {
        case HitRoute::ApplyLocal:
            return "apply";
        case HitRoute::SendToOwner:
            return "send-to-owner";
        case HitRoute::SendToTarget:
            return "send-to-target";
        case HitRoute::Drop:
            return "drop";
        }
        return "?";
    }

    // A hit on an enemy at its damage entry (vtable +0x8C), on PC `self`. `owner` runs the enemy's
    // AI (its room owner). `fromNetwork`: the glue is applying an EnemyHit it received.
    //   owner here:  local player -> apply; puppet -> drop (the shooter's PC sends EnemyHit, which
    //                comes back with fromNetwork); other -> apply.
    //   owner there: local player -> send EnemyHit; puppet -> drop; other -> drop (the owner's
    //                copy of the same event decides).
    inline HitRoute RouteEnemyHit(Player self, Player owner, Actor attacker, bool fromNetwork = false)
    {
        if (fromNetwork)
            return HitRoute::ApplyLocal;
        bool owned = self == owner;
        switch (attacker)
        {
        case Actor::LocalPlayer:
            return owned ? HitRoute::ApplyLocal : HitRoute::SendToOwner;
        case Actor::Puppet:
            return HitRoute::Drop;
        case Actor::Other:
            break;
        }
        return owned ? HitRoute::ApplyLocal : HitRoute::Drop;
    }

    // An enemy's attack on a player character (player vtable +0x88 = 0x512570, or a grab phase
    // write 0x517340), on PC `self`; `owner` runs the attacking enemy's AI.
    //   owner here:  target local -> apply; target puppet -> send PlayerHit/Grab to its PC.
    //   owner there: drop either way (the owner's enemy decides; a hit on the local player comes
    //                as PlayerHit, applied with fromNetwork).
    inline HitRoute RoutePlayerHit(Player self, Player owner, Actor target, bool fromNetwork = false)
    {
        if (fromNetwork)
            return target == Actor::LocalPlayer ? HitRoute::ApplyLocal : HitRoute::Drop;
        if (self != owner)
            return HitRoute::Drop;
        switch (target)
        {
        case Actor::LocalPlayer:
            return HitRoute::ApplyLocal;
        case Actor::Puppet:
            return HitRoute::SendToTarget;
        case Actor::Other:
            break;
        }
        return HitRoute::ApplyLocal;
    }

    // ---- Takeover ---------------------------------------------------------------------------------

    // What the new owner does to one enemy it takes over (Co-op "Owner change in a room"), after
    // writing the state into the unit: setAction (vtable +0xFC, 0x4CC670, ret 0x10) with step 0, so
    // the sub re-inits from scratch (motion, timers) on this PC.
    struct TakeoverAction
    {
        bool setAction = false; // false: leave the routine as it is (dead, dying, init)
        uint8_t routine = 0;
        uint8_t sub = 0;
        uint32_t arg = 0;
    };

    inline constexpr uint8_t kTypeCrow = 0x2B;
    inline constexpr uint8_t kTypeQueenLeech = 0x47;

    inline TakeoverAction ChooseTakeoverAction(const EnemyState& s)
    {
        TakeoverAction a;
        if (s.Dead() || s.routine == 4 || s.routine == 0)
            return a; // corpse / death plays out; routine 0 (init) runs by itself
        if (s.routine == 2)
        {
            // A reaction in progress: back to the decide state (sub 0 of routine 1). Not for the
            // crow, whose routine 2 is the fall (it plays out).
            if (s.type == kTypeCrow)
                return a;
            a.setAction = true;
            a.routine = 1;
            return a;
        }
        if (s.type == kTypeQueenLeech && s.routine == 1)
        {
            // The Queen Leech's AI pushes some of its subs (0x4C4350 saves the action at +0x67B4..+0x67C0, arg 1) and
            // they pop back at their end (0x4C4320); one entered with any other arg ends in setAction(1, 16), and sub
            // 16's handler is empty (0x9E2AC0): its dispatcher (0x4C24D0..0x4C251E) runs while step is 0, so the frame
            // never ended. A takeover can't restart a pushed sub (a puppet has no saved action): the host taking the
            // leech over from the guest in sub 11 (the guest in pl18 first, split 11) hung (16 Dec 2026). Its AI
            // starts again at its decide state, sub 0.
            a.setAction = true;
            a.routine = 1;
            return a;
        }
        a.setAction = true;
        a.routine = s.routine;
        a.sub = s.sub;
        a.arg = s.arg;
        return a;
    }

    struct Takeover
    {
        uint16_t room = kNoRoom;
        bool fromHandoff = false;                   // states from the old owner's EnemyHandoff (else our last batch)
        std::vector<EnemyState> states;             // write each into its unit, then ChooseTakeoverAction
        std::vector<combat::EnemyHit> unackedHits;  // our hits the old owner never applied: apply them now
    };

    // ---- Puppets ----------------------------------------------------------------------------------

    enum class PuppetStatus : uint8_t
    {
        Unknown, // no state from the owner yet: hold the unit (skip the routine, write nothing)
        Drive,   // write the sampled state (pos, yaw, motion, speed, life, attr, state, mesh bits)
        Dying,   // the owner reported its death: the state is the death state; copy it once (the
                 // `deaths` list), then let the unit's own routines run and stop writing
    };

    // M14: the non-playable frames that still exchange enemy states and deaths (the glue's
    // EnemyOnEventFrame): an event (room phase 13) or a movie (12) while the player is still in the
    // room the enemies were last synced in. A kill can start the event that waits for it (tr06 T10,
    // EventProcWait 30). Not a door or a load (the room changes; the next room's messages wait for
    // its SetRoom), not the menus (the game is paused) and not a game over (14).
    inline constexpr int kRoomPhaseMovie = 12;
    inline constexpr int kRoomPhaseEvent = 13;
    inline bool ExchangeOnEventFrame(int roomPhase, uint16_t playerRoom, uint16_t syncedRoom)
    {
        return (roomPhase == kRoomPhaseMovie || roomPhase == kRoomPhaseEvent) && playerRoom != kNoRoom && playerRoom == syncedRoom;
    }

    // A puppet whose death was copied runs its own routines, which must not leave the owner's
    // death (M13, in game at 400 ms / 10% loss): a zombie's death routine rolled a "get back up"
    // on the puppet (routine 1, life 10) while the owner's lay dead (routine 4 sub 3); a death
    // copied before the owner's routine changed (routine 1 sub 5, life -7) kept the puppet standing
    // in routine 1 (the owner's went to routine 4 from a hit the puppet never takes); and corpses
    // came to rest 87 and 260 units from the owner's. Checked every frame after the copy.
    enum class DyingFix : uint8_t
    {
        None,
        Recopy,       // write the owner's newest (dead) state again, routine step 0
        SnapPosition, // the same death sub-state as the owner's, which is at rest elsewhere: move it
        Settle,       // M14: the corpse plays another motion than the owner's resting one: drive it
                      // from the owner's state from now on (its own routines stop)
    };

    inline constexpr float kCorpseSnapDistance = 24.0f;
    inline constexpr uint32_t kDyingRoutineMismatchMs = 1500;
    inline constexpr uint32_t kEnemyRoutineLive = 1; // +0x67A4: the AI's own routine (moves, attacks)

    // `owner`: the owner's newest state; `ownerAtRest`: its last two samples have the same position;
    // `routineMismatchMs`: for how long the local routine has differed from the owner's newest;
    // `motionMismatchMs`: for how long the local layer-0 motion has differed from the owner's newest
    // (M14: a type 0x51 corpse on the guest looped motion 0x0C in routine 4/3 while the owner's lay
    // in 0x16; the game counted it alive, see EventProcWait 30 in story_glue).
    inline DyingFix CheckDyingPuppet(const EnemyState& owner, bool ownerAtRest, int32_t localHp, uint32_t localRoutine,
                                     uint32_t localSub, const float localPos[3], uint32_t routineMismatchMs = 0,
                                     uint32_t motionMismatchMs = 0)
    {
        if (!owner.Dead())
            return DyingFix::None; // the owner's got back up: Sample drives the puppet again
        if (localHp > 0)
            return DyingFix::Recopy;
        if (!ownerAtRest)
            return DyingFix::None; // still playing the death out
        // M14: back in the live AI routine (1) with no life left, while the owner's has left it: at
        // once. After tr06's Movie 8 a guest zombie came back from the event in routine 1 sub 13 (a
        // lunge) at -1 HP and lunged for the 1.5 s below before it lay down again.
        if (localRoutine == kEnemyRoutineLive && owner.routine != kEnemyRoutineLive)
            return DyingFix::Recopy;
        if (localRoutine != owner.routine)
            return routineMismatchMs >= kDyingRoutineMismatchMs ? DyingFix::Recopy : DyingFix::None;
        if (motionMismatchMs >= kDyingRoutineMismatchMs)
            return DyingFix::Settle;
        if (localSub != owner.sub)
            return DyingFix::None;
        float dx = localPos[0] - owner.pos[0], dy = localPos[1] - owner.pos[1], dz = localPos[2] - owner.pos[2];
        return dx * dx + dy * dy + dz * dz > kCorpseSnapDistance * kCorpseSnapDistance ? DyingFix::SnapPosition : DyingFix::None;
    }

    // A Recopy into a death routine the owner's unit has only just entered starts the puppet's own copy of it at its
    // first step (sub 0), as the owner's did, instead of driving the corpse from the owner's later sub-states. That
    // step draws the death's effects: a zombie's blood pool (uEnemy10::enemyDead sub 0). Dec 2026 (sh14, sh01): the
    // puppet zombies' own routines ran ~0.2 s behind (routine 2 sub 2 when the owner's went to 4 sub 0); the
    // routine-mismatch time counts from the death copy, so the Recopy came at once, and the corpse, at rest, was then
    // driven: no blood pool on the non-owner's PC for any zombie killed. `ownerRoutineAgeMs`: how long ago the
    // owner's newest state entered its current routine (as seen here; very large when not seen).
    inline constexpr uint32_t kDeathRoutineFreshMs = 600;
    inline bool RecopyFromRoutineStart(uint32_t localRoutine, const EnemyState& owner, uint32_t ownerRoutineAgeMs)
    {
        return owner.Dead() && localRoutine != owner.routine && (owner.sub == 0 || ownerRoutineAgeMs < kDeathRoutineFreshMs);
    }

    // The first frame a puppet is Dying here: what the death copy does. A unit can be dead here already when it
    // becomes a puppet: its room was this PC's and the other player's arrival handed it over (a shared room is
    // the host's), or a takeover went back and forth. Copied from step 0, the corpse played its death fall again
    // and was pulled back to the owner's resting one 1.5 s later (DyingFix::Settle): the guest's two Plague
    // Crawler corpses in sh15 when the host came in (16 Dec 2026, motion 0x0D for 1.5 s, then 0x19).
    enum class FirstDeath : uint8_t
    {
        FromStart,   // alive here: copy the owner's death state at step 0, its own routines play the death
        GoOn,        // dead here already, the owner's still plays its death: its own death goes on as it is
        Corpse,      // dead here already and the owner's corpse rests: placed on the owner's state, driven from it
    };
    inline FirstDeath FirstDeathCopy(int32_t localHp, const EnemyState& owner, bool ownerAtRest)
    {
        if (localHp > 0 || !owner.Dead())
            return FirstDeath::FromStart;
        return ownerAtRest ? FirstDeath::Corpse : FirstDeath::GoOn;
    }

    struct PuppetTarget
    {
        EnemyNetId id;
        PuppetStatus status = PuppetStatus::Unknown;
        EnemyState state;
    };

    // One of the glue's local enemy units (for CompareRoster).
    struct LocalEnemy
    {
        EnemyNetId id;
        uint8_t type = 0;
    };

    struct RosterCheck
    {
        bool haveRoster = false;
        std::vector<SpawnEntry> missingLocally; // the owner has it, this PC doesn't (spawn it or log)
        std::vector<LocalEnemy> extraLocally;   // this PC has it, the owner doesn't (hide / remove it)
        std::vector<LocalEnemy> typeMismatch;   // same id, another type (remove it)
        bool Ok() const { return haveRoster && missingLocally.empty() && extraLocally.empty() && typeMismatch.empty(); }
    };

    // ---- Results ----------------------------------------------------------------------------------

    struct ShotReplay
    {
        combat::ShotFired shot;
        int count = 1; // events to replay (changeState(1, 5|6, 0) each)
    };

    // What the glue must do, in this order.
    struct EnemyApply
    {
        std::vector<Takeover> takeovers;              // this PC now runs these units' AI
        std::vector<uint16_t> becamePuppets;          // this PC no longer runs the AI of this room's units
        std::vector<combat::EnemyHit> enemyHits;      // owner: +0x8C with the attacker's puppet (fromNetwork)
        std::vector<combat::PlayerHit> playerHits;    // local unit +0x88, the enemy's puppet as attacker
        std::vector<combat::GrabEvent> grabs;         // local unit 0x517340(phase), life -= damage
        std::vector<EnemyState> deaths;               // puppets: copy routine/sub/attr/state/meshBits once
        std::vector<ShotReplay> shots;                // the other player's puppet fires / reloads
        std::vector<uint16_t> rosterChanged;          // run CompareRoster
        std::vector<combat::PlayerDied> playerDied;
        std::vector<combat::GameOver> gameOver;

        void Clear() { *this = EnemyApply{}; }
    };

    struct EnemyOutbox
    {
        Outbox reliable;
        Outbox unreliable; // EnemyRoomBatch parts, each <= net::kMaxUnreliableSize
        void Clear()
        {
            reliable.clear();
            unreliable.clear();
        }
    };

    // Per-unit extras (LeechPieces, BossState) played back with the same delay as the puppet's
    // EnemyState (interpDelayMs), on the same clock: each carries the low 16 bits of the owner's clock
    // (ExpandOwnerStamp) and At(t) gives the newest entry sent at or before the playback time t =
    // owner's now - interpDelayMs, nullptr while none is that old. Applying the newest put Marcus's
    // leech pieces ~6 frames ahead of the body they hang on (M7: frames 284 / 290; M11). M11 timed them
    // by this PC's arrival time, which drifts from the EnemyState's clock with the network's jitter
    // and gave the oldest entry while none was old enough (ahead of the body again); M12 review.
    template <class T>
    class DelayedLatest
    {
    public:
        static constexpr size_t kMax = 64;
        // In the owner's order; an entry not after the last one (reordered, or repeated) is dropped.
        void Push(T value, uint32_t ownerMs)
        {
            if (!m_q.empty() && static_cast<int32_t>(ownerMs - m_q.back().timeMs) <= 0)
                return;
            if (m_q.size() >= kMax)
                m_q.erase(m_q.begin());
            m_q.push_back({std::move(value), ownerMs});
        }
        // nullptr while empty or nothing was sent at or before `playbackMs`. ageMs (optional): how
        // far the returned entry is behind the playback time.
        const T* At(uint32_t playbackMs, uint32_t* ageMs = nullptr)
        {
            size_t n = 0;
            for (size_t i = 0; i < m_q.size(); i++)
                if (static_cast<int32_t>(playbackMs - m_q[i].timeMs) >= 0)
                    n = i + 1;
            if (n == 0)
                return nullptr;
            m_q.erase(m_q.begin(), m_q.begin() + static_cast<std::ptrdiff_t>(n - 1));
            if (ageMs != nullptr)
                *ageMs = playbackMs - m_q.front().timeMs;
            return &m_q.front().value;
        }
        size_t Size() const { return m_q.size(); }
        void Clear() { m_q.clear(); }

    private:
        struct Entry
        {
            T value;
            uint32_t timeMs = 0;
        };
        std::vector<Entry> m_q;
    };

    // The owner's full clock from the low 16 bits it sent, taken as the value nearest `ownerNowMs`
    // (this PC's estimate of the owner's clock). Messages younger than 32 s are placed exactly.
    inline uint32_t ExpandOwnerStamp(uint16_t stamp, uint32_t ownerNowMs)
    {
        uint32_t t = (ownerNowMs & 0xFFFF0000u) | stamp;
        int32_t d = static_cast<int32_t>(t - ownerNowMs);
        if (d > 0x8000)
            t -= 0x10000u;
        else if (d < -0x8000)
            t += 0x10000u;
        return t;
    }

    struct EnemySyncConfig
    {
        Player self = Player::Host;
        uint8_t localCharacter = kRebecca;
        uint32_t sendIntervalMs = 50;   // 20 Hz
        uint32_t interpDelayMs = 100;   // playback delay behind the owner's clock
        uint32_t handoffWaitMs = 1000;  // new owner: wait this long for EnemyHandoff, then take over from the last batch
        uint32_t rosterGraceMs = 500;   // non-owner: a batch's roster version may lead the roster this long
    };

    struct EnemySyncStats
    {
        uint32_t batchesSent = 0;      // samples sent (each 1..8 parts)
        uint32_t partsSent = 0;
        uint32_t enemiesDropped = 0;   // past kMaxBatchEnemies
        uint32_t statesReceived = 0;
        uint32_t statesStale = 0;      // older than one already received for that enemy
        uint32_t statesIgnored = 0;    // another room, or this PC owns the room
        uint32_t rejected = 0;         // malformed messages
        uint32_t deathsStale = 0;      // EnemyDied older than a state already taken (the enemy got back up)
        uint32_t hitsSent = 0;
        uint32_t hitsApplied = 0;
        uint32_t hitsDuplicate = 0;
        uint32_t hitsMisrouted = 0;    // received for a room this PC doesn't own (the sender replays it)
        uint32_t hitsReplayed = 0;     // our unacked hits returned in a takeover
        uint32_t playerHitsSent = 0;
        uint32_t playerHitsApplied = 0;
        uint32_t playerHitsDuplicate = 0;
        uint32_t handoffsSent = 0;
        uint32_t takeovers = 0;
        uint32_t takeoverTimeouts = 0; // takeovers without EnemyHandoff
        uint32_t spectateMoves = 0;    // a shared room's AI moved because a player started or stopped spectating (M10)
        uint32_t rostersSent = 0;
        uint32_t spawnRequests = 0;
        uint32_t deathsSent = 0;
        uint32_t revived = 0;          // puppets whose owner state was alive again after a death
        uint32_t restartsReceived = 0; // EnemyRestart: the peer's EnemySync was made anew
    };

    // ---- EnemySync --------------------------------------------------------------------------------

    enum class RoomMode : uint8_t
    {
        None,            // no local room (loading)
        Owner,           // this PC runs the AI of the local room's enemies
        Puppet,          // the other PC does; the units follow its states
        AwaitingHandoff, // this PC just became the owner while the old owner is still in the room:
                         // units hold until EnemyHandoff (or handoffWaitMs)
    };

    class EnemySync
    {
    public:
        // Fills `out` with the live enemy units of `room` (any order; dead ones too). May return
        // nothing when the room's units are gone (then the last sample is used for a hand-off).
        using Collector = std::function<void(uint16_t room, std::vector<EnemyState>& out)>;

        explicit EnemySync(const EnemySyncConfig& config = {}) : m_cfg(config) {}
        // The players swapped characters (swap.h): hits and states name this PC's new character.
        void SetLocalCharacter(uint8_t character) { m_cfg.localCharacter = character; }

        void SetCollector(Collector c) { m_collect = std::move(c); }

        // Right after construction, before anything else is sent: the peer forgets the seqs of this PC's
        // EnemySync before this one (EnemyRestart).
        void Begin(EnemyOutbox& out) { Post(out.reliable, EnemyMessage::Restart, EnemyRestart{}); }

        Player Self() const { return m_cfg.self; }
        Player Peer() const { return sync::Other(m_cfg.self); }
        const sync::RoomOwnership& Ownership() const { return m_own; }
        uint16_t LocalRoom() const { return m_own.RoomOf(m_cfg.self); }
        uint16_t PeerRoom() const { return m_own.RoomOf(Peer()); }
        RoomMode Mode() const { return m_mode; }
        const EnemySyncStats& Stats() const { return m_stats; }
        size_t RemoteCount() const { return m_remote.size(); }
        size_t PendingHandoffCount() const { return m_pendingHandoffs.size(); }
        bool PeerHere() const { return LocalRoom() != kNoRoom && PeerRoom() == LocalRoom(); }

        // This PC runs the AI of the enemies of `room`.
        bool RunsAi(uint16_t room) const
        {
            if (room == LocalRoom())
                return m_mode == RoomMode::Owner;
            return OwnerOf(room) == m_cfg.self;
        }
        // Who runs the AI of `room` (RoomOwnership: the host in a shared room), except that a shared
        // room goes to the player who plays in it while the other one spectates (Co-op M10: each of
        // the playing player's hits on a spectator-owned enemy was a round trip).
        Player OwnerOf(uint16_t room) const
        {
            Player o = m_own.Owner(room);
            bool shared = room != kNoRoom && m_own.RoomOf(Player::Host) == room && m_own.RoomOf(Player::Guest) == room;
            if (shared && Spectating(o) && !Spectating(sync::Other(o)))
                return sync::Other(o);
            return o;
        }
        bool Spectating(Player p) const { return m_spectating[static_cast<int>(p)]; }
        Player AiOwner(uint16_t room) const { return RunsAi(room) ? m_cfg.self : Peer(); }

        // The unit must be driven as a puppet (skip its AI routine).
        bool IsPuppet(const EnemyNetId& id) const
        {
            return id.room == LocalRoom() && (m_mode == RoomMode::Puppet || m_mode == RoomMode::AwaitingHandoff);
        }

        HitRoute RouteEnemyHit(const EnemyNetId& target, Actor attacker, bool fromNetwork = false) const
        {
            return enemy::RouteEnemyHit(m_cfg.self, AiOwner(target.room), attacker, fromNetwork);
        }
        HitRoute RoutePlayerHit(const EnemyNetId& attacker, Actor target, bool fromNetwork = false) const
        {
            return enemy::RoutePlayerHit(m_cfg.self, AiOwner(attacker.room), target, fromNetwork);
        }

        // ---- Rooms ----

        // Player `p` is now in `room` (kNoRoom while loading). Call for both players, in the order
        // the changes are learned (the local one at the room change, the peer's from PlayerRoom).
        void SetRoom(Player p, uint16_t room, uint32_t nowMs, EnemyOutbox& out, EnemyApply& apply)
        {
            uint16_t localBefore = LocalRoom();
            RoomMode modeBefore = m_mode;
            bool ranAi = modeBefore == RoomMode::Owner;
            if (m_own.RoomOf(p) == room)
                return;
            m_own.SetRoom(p, room);
            uint16_t local = LocalRoom();

            if (p == m_cfg.self)
            {
                // Leaving a room whose AI we ran while the peer stays in it: it takes over.
                if (ranAi && localBefore != kNoRoom && PeerRoom() == localBefore)
                    SendHandoff(localBefore, nowMs, out);
                EnterRoom(local, nowMs, apply);
                return;
            }

            // The peer moved.
            if (local == kNoRoom)
                return;
            bool ownNow = OwnerOf(local) == m_cfg.self;
            if ((ranAi || modeBefore == RoomMode::AwaitingHandoff) && !ownNow)
            {
                // The host walked into the guest's room: the guest hands it over.
                if (ranAi)
                    SendHandoff(local, nowMs, out);
                SetPuppetMode(local, apply);
            }
            else if (modeBefore == RoomMode::Puppet && ownNow)
            {
                // The owner left our room: take over, from its EnemyHandoff.
                BeginAwait(local, nowMs, apply);
            }
            else if (ranAi && room == local)
            {
                // The peer entered our room: it needs the roster and states at once.
                m_rosterDirty = true;
                m_forceSend = true;
            }
        }

        // Player `p` spectates (its player watches the other one) or plays again. In a shared room
        // that can move the AI (OwnerOf): the old owner hands the units over, the new one takes them
        // from its hand-off as on a room change. A player who starts spectating: call before its
        // SetRoom; one who stops: after it (the glue, EnemyOnPlayable, also waits a few frames).
        void SetSpectating(Player p, bool spectating, uint32_t nowMs, EnemyOutbox& out, EnemyApply& apply)
        {
            if (Spectating(p) == spectating)
                return;
            uint16_t local = LocalRoom();
            bool before = local != kNoRoom && OwnerOf(local) == m_cfg.self;
            m_spectating[static_cast<int>(p)] = spectating;
            if (local == kNoRoom || !PeerHere())
                return;
            bool now = OwnerOf(local) == m_cfg.self;
            if (before == now)
                return;
            m_stats.spectateMoves++;
            if (m_mode == RoomMode::Owner || m_mode == RoomMode::AwaitingHandoff)
            {
                if (m_mode == RoomMode::Owner)
                    SendHandoff(local, nowMs, out);
                SetPuppetMode(local, apply);
            }
            else if (m_mode == RoomMode::Puppet && now)
                BeginAwait(local, nowMs, apply);
        }

        // The connection is gone (or the peer is no longer playing): every unit here is ours.
        void OnDisconnect(uint32_t nowMs, EnemyApply& apply)
        {
            m_own.SetRoom(Peer(), kNoRoom);
            m_spectating[static_cast<int>(Peer())] = false;
            if (m_mode == RoomMode::Puppet || m_mode == RoomMode::AwaitingHandoff)
                TakeOver(LocalRoom(), nullptr, nowMs, apply);
            m_pendingHandoffs.clear();
            m_unackedHits.clear();
            m_lastHitIn = 0;
            m_lastPlayerHitIn = 0;
            m_shots.Reset();
            m_haveOffset = false;
        }

        // A load replaces this PC's units while the session goes on (a guest's hard resync: the host's
        // save record, from the title screen). The record builds them in their spawn state (sh2a's
        // Centurion: routine 0, no motion), and when this PC runs the room's AI (the host spectating)
        // nobody sends their live states back, so they stay that way on both PCs. Keeps the live states
        // of the room whose AI we run now; ResumeAfterReload puts them back. Returns how many.
        size_t HoldForReload()
        {
            m_reload = EnemyHandoff{};
            if (m_mode != RoomMode::Owner || LocalRoom() == kNoRoom)
                return 0;
            m_reload.room = LocalRoom();
            Collect(m_reload.room, m_reload.states);
            if (m_reload.states.size() > kMaxBatchEnemies)
                m_reload.states.resize(kMaxBatchEnemies);
            m_reload.hitAck = m_lastHitIn;
            if (m_reload.states.empty())
                m_reload.room = kNoRoom;
            return m_reload.states.size();
        }

        // The first playable frame after that load: if we still run the AI of the same room, its units
        // take the kept states (a Takeover, fromHandoff). Kept states of another room are dropped.
        bool ResumeAfterReload(uint32_t nowMs, EnemyApply& apply)
        {
            EnemyHandoff h = std::move(m_reload);
            m_reload = EnemyHandoff{};
            if (h.room == kNoRoom || h.room != LocalRoom() || m_mode != RoomMode::Owner)
                return false;
            TakeOver(h.room, &h, nowMs, apply);
            return true;
        }

        // ---- Per frame ----

        void Update(uint32_t nowMs, EnemyOutbox& out, EnemyApply& apply)
        {
            if (m_mode == RoomMode::AwaitingHandoff && nowMs - m_awaitSince >= m_cfg.handoffWaitMs)
            {
                m_stats.takeoverTimeouts++;
                TakeOver(LocalRoom(), nullptr, nowMs, apply);
            }
            if (m_mode == RoomMode::Puppet && m_rosterWantedSince != 0 && nowMs - m_rosterWantedSince >= m_cfg.rosterGraceMs &&
                nowMs - m_lastSpawnRequest >= 1000)
            {
                Post(out.reliable, EnemyMessage::SpawnRequest, EnemySpawnRequest{LocalRoom()});
                m_lastSpawnRequest = nowMs;
                m_stats.spawnRequests++;
            }
            if (m_mode != RoomMode::Owner || !PeerHere() || !m_collect)
                return;
            // A takeover in `apply` isn't written into the units yet (the glue applies it after Update): a batch now
            // would send the units as this PC had them before, its own fresh spawns (m_forceSend keeps the send for
            // the next frame). The host that came into sh15 sent the guest's crawler corpse as alive at its spawn
            // point: the guest's puppet stood up there, then fell again (16 Dec 2026).
            if (!apply.takeovers.empty())
                return;
            if (!m_forceSend && m_sentOnce && nowMs - m_lastSend < m_cfg.sendIntervalMs)
                return;
            // Keep the average rate at sendIntervalMs when frames don't divide it (16 ms frames:
            // 48/64 ms alternately), but never send a burst to catch up.
            if (m_sentOnce && !m_forceSend && nowMs - m_lastSend < 2 * m_cfg.sendIntervalMs)
                m_lastSend += m_cfg.sendIntervalMs;
            else
                m_lastSend = nowMs;
            m_forceSend = false;
            m_sentOnce = true;
            uint16_t room = LocalRoom();
            std::vector<EnemyState> states;
            Collect(room, states);
            m_lastSample = states;
            m_lastSampleRoom = room;
            m_seq++;

            // Roster: membership (id, type) changed, or the peer just came in.
            std::vector<std::pair<uint32_t, uint8_t>> members;
            for (const auto& s : states)
                members.emplace_back(s.id.Key(), s.type);
            if (m_rosterDirty || members != m_rosterMembers)
            {
                m_rosterDirty = false;
                m_rosterMembers = std::move(members);
                EnemySpawnInfo info;
                info.room = room;
                info.version = ++m_rosterVersion;
                for (const auto& s : states)
                    info.entries.push_back(SpawnEntryOf(s));
                if (info.entries.size() > kMaxBatchEnemies)
                    info.entries.resize(kMaxBatchEnemies);
                Post(out.reliable, EnemyMessage::SpawnInfo, info);
                m_stats.rostersSent++;
            }

            // Deaths, once per enemy.
            for (const auto& s : states)
                if (!s.Dead())
                    m_deathSent.erase(s.id.Key()); // got back up: its next death is reported again
                else if (m_deathSent.insert(s.id.Key()).second)
                {
                    Post(out.reliable, EnemyMessage::Died, EnemyDied{s, m_seq});
                    m_stats.deathsSent++;
                }

            EnemyRoomBatch whole;
            whole.room = room;
            whole.rosterVersion = m_rosterVersion;
            whole.seq = m_seq;
            whole.timeMs = nowMs;
            whole.hitAck = m_lastHitIn;
            whole.states = std::move(states);
            size_t dropped = 0;
            for (const auto& part : SplitBatch(whole, &dropped))
            {
                Post(out.unreliable, BatchMessageType(part.part), part);
                m_stats.partsSent++;
            }
            m_stats.enemiesDropped += static_cast<uint32_t>(dropped);
            m_stats.batchesSent++;
        }

        // A received enemy/combat message. False if malformed (dropped).
        bool OnMessage(uint16_t type, const uint8_t* data, size_t size, uint32_t nowMs, EnemyApply& apply, EnemyOutbox& out)
        {
            (void)out; // answers (roster, states) go out from Update
            bool ok = Dispatch(type, data, size, nowMs, apply);
            if (!ok)
                m_stats.rejected++;
            return ok;
        }
        bool OnMessage(uint16_t type, const std::vector<uint8_t>& payload, uint32_t nowMs, EnemyApply& apply, EnemyOutbox& out)
        {
            return OnMessage(type, payload.data(), payload.size(), nowMs, apply, out);
        }

        // ---- Puppets ----

        // The owner's clock now, as the puppets' playback sees it (the EnemyState batches' offset);
        // false before the first batch. The puppets play at OwnerNow - PlaybackDelayMs.
        bool OwnerNow(uint32_t nowMs, uint32_t& ownerMs) const
        {
            if (!m_haveOffset)
                return false;
            ownerMs = nowMs - static_cast<uint32_t>(m_offset);
            return true;
        }
        uint32_t PlaybackDelayMs() const { return m_cfg.interpDelayMs; }

        // The state to show for a puppet now: interpolated between the two owner samples around
        // (now - clock offset - interpDelayMs); past the newest, the newest.
        PuppetStatus Sample(const EnemyNetId& id, uint32_t nowMs, EnemyState& out) const
        {
            auto it = m_remote.find(id.Key());
            if (it == m_remote.end())
                return PuppetStatus::Unknown;
            const Remote& r = it->second;
            if (r.dying)
            {
                out = r.deathState;
                return PuppetStatus::Dying;
            }
            if (r.count == 0)
                return PuppetStatus::Unknown;
            uint32_t t = nowMs - static_cast<uint32_t>(m_offset) - m_cfg.interpDelayMs;
            int i = r.count - 1;
            while (i > 0 && static_cast<int32_t>(r.At(i).timeMs - t) > 0)
                i--;
            const Remote::Entry& a = r.At(i);
            out = a.state;
            if (static_cast<int32_t>(a.timeMs - t) > 0 || i == r.count - 1)
                return PuppetStatus::Drive;
            const Remote::Entry& b = r.At(i + 1);
            float f = static_cast<float>(t - a.timeMs) / static_cast<float>(b.timeMs - a.timeMs);
            for (int k = 0; k < 3; k++)
                out.pos[k] = a.state.pos[k] + (b.state.pos[k] - a.state.pos[k]) * f;
            out.yaw = game::LerpAngle(a.state.yaw, b.state.yaw, f);
            LerpRotation(a.state.rot, b.state.rot, f, out.rot);
            if (a.state.motion0 == b.state.motion0 && b.state.frame0 >= a.state.frame0)
                out.frame0 = a.state.frame0 + (b.state.frame0 - a.state.frame0) * f;
            if (a.state.motion1 == b.state.motion1 && b.state.frame1 >= a.state.frame1)
                out.frame1 = a.state.frame1 + (b.state.frame1 - a.state.frame1) * f;
            return PuppetStatus::Drive;
        }

        // The owner's newest state of a puppet (also while dying), and whether its last two samples
        // have the same position (a corpse at rest). False when none was received.
        bool Newest(const EnemyNetId& id, EnemyState& out, bool* atRest = nullptr) const
        {
            auto it = m_remote.find(id.Key());
            if (it == m_remote.end())
                return false;
            const Remote& r = it->second;
            if (atRest != nullptr)
                *atRest = false;
            if (r.count == 0)
            {
                if (!r.dying)
                    return false;
                out = r.deathState;
                return true;
            }
            out = r.At(r.count - 1).state;
            if (atRest != nullptr && r.count >= 2)
            {
                const EnemyState& prev = r.At(r.count - 2).state;
                float dx = out.pos[0] - prev.pos[0], dy = out.pos[1] - prev.pos[1], dz = out.pos[2] - prev.pos[2];
                *atRest = dx * dx + dy * dy + dz * dz < 0.25f;
            }
            return true;
        }

        // Every puppet of the local room the owner has told us about.
        std::vector<PuppetTarget> Targets(uint32_t nowMs) const
        {
            std::vector<PuppetTarget> out;
            if (m_mode != RoomMode::Puppet && m_mode != RoomMode::AwaitingHandoff)
                return out;
            for (const auto& [key, r] : m_remote)
            {
                PuppetTarget t;
                t.id = r.id;
                t.status = Sample(r.id, nowMs, t.state);
                out.push_back(t);
            }
            return out;
        }

        // The newest owner state of each puppet (what a takeover would use).
        std::vector<EnemyState> LastKnown() const
        {
            std::vector<EnemyState> out;
            for (const auto& [key, r] : m_remote)
                if (r.dying)
                    out.push_back(r.deathState);
                else if (r.count > 0)
                    out.push_back(r.At(r.count - 1).state);
            return out;
        }

        // Compares the glue's enemy units of the local room with the owner's roster.
        RosterCheck CompareRoster(const std::vector<LocalEnemy>& local) const
        {
            RosterCheck c;
            if (!m_haveRoster || m_roster.room != LocalRoom())
                return c;
            c.haveRoster = true;
            std::map<uint32_t, const SpawnEntry*> owner;
            for (const auto& e : m_roster.entries)
                owner[e.id.Key()] = &e;
            std::set<uint32_t> seen;
            for (const auto& u : local)
            {
                auto it = owner.find(u.id.Key());
                if (it == owner.end())
                    c.extraLocally.push_back(u);
                else if (it->second->type != u.type)
                    c.typeMismatch.push_back(u);
                seen.insert(u.id.Key());
            }
            for (const auto& e : m_roster.entries)
                if (!seen.count(e.id.Key()))
                    c.missingLocally.push_back(e);
            return c;
        }
        const EnemySpawnInfo* Roster() const { return m_haveRoster ? &m_roster : nullptr; }

        // ---- Sending combat events ----

        // A local player's hit on an enemy the peer runs (RouteEnemyHit == SendToOwner). Kept until
        // the owner acks it; a takeover returns it if it never was.
        void SendEnemyHit(combat::EnemyHit hit, EnemyOutbox& out)
        {
            hit.seq = ++m_hitSeq;
            if (hit.attacker == kNoCharacter)
                hit.attacker = m_cfg.localCharacter;
            m_unackedHits.push_back(hit);
            if (m_unackedHits.size() > kMaxUnackedHits)
                m_unackedHits.erase(m_unackedHits.begin());
            combat::Post(out.reliable, combat::CombatMessage::EnemyHit, hit);
            m_stats.hitsSent++;
        }

        // An owned enemy's attack on the puppet (RoutePlayerHit == SendToTarget).
        void SendPlayerHit(combat::PlayerHit hit, EnemyOutbox& out)
        {
            hit.seq = ++m_playerHitSeq;
            combat::Post(out.reliable, combat::CombatMessage::PlayerHit, hit);
            m_stats.playerHitsSent++;
        }
        void SendGrab(combat::GrabEvent g, EnemyOutbox& out)
        {
            g.seq = ++m_playerHitSeq;
            combat::Post(out.reliable, combat::CombatMessage::Grab, g);
        }

        // The local character entered think (1, 5) / (1, 6).
        void SendShot(combat::ShotFired s, EnemyOutbox& out)
        {
            s.character = m_cfg.localCharacter;
            s.counter = ++m_shotCounter;
            combat::Post(out.reliable, combat::CombatMessage::ShotFired, s);
        }
        void SendPlayerDied(const combat::PlayerDied& d, EnemyOutbox& out)
        {
            combat::Post(out.reliable, combat::CombatMessage::PlayerDied, d);
        }
        void SendGameOver(const combat::GameOver& g, EnemyOutbox& out)
        {
            combat::Post(out.reliable, combat::CombatMessage::GameOver, g);
        }

        size_t UnackedHits() const { return m_unackedHits.size(); }

        static constexpr size_t kMaxUnackedHits = 64;
        static constexpr int kHistory = 8; // states kept per puppet

    private:
        struct Remote
        {
            struct Entry
            {
                uint32_t timeMs = 0;
                EnemyState state;
            };
            EnemyNetId id;
            Entry ring[kHistory];
            int head = 0;
            int count = 0;
            uint32_t lastSeq = 0;
            bool haveSeq = false;
            bool dying = false;
            EnemyState deathState;

            const Entry& At(int i) const { return ring[(head + i) % kHistory]; }
            void Push(uint32_t timeMs, const EnemyState& s)
            {
                if (count > 0 && static_cast<int32_t>(timeMs - At(count - 1).timeMs) <= 0)
                    return; // same sample time: keep the first
                if (count == kHistory)
                {
                    head = (head + 1) % kHistory;
                    count--;
                }
                ring[(head + count) % kHistory] = Entry{timeMs, s};
                count++;
            }
        };

        static constexpr uint32_t kPendingHandoffMs = 5000;
        static constexpr size_t kMaxPendingHandoffs = 8;

        struct PendingHandoff
        {
            EnemyHandoff handoff;
            uint32_t arrivedMs = 0;
        };

        void Collect(uint16_t room, std::vector<EnemyState>& states)
        {
            states.clear();
            if (m_collect)
                m_collect(room, states);
            for (auto& s : states)
                s.id.room = room;
            std::sort(states.begin(), states.end(), [](const EnemyState& a, const EnemyState& b) { return a.id < b.id; });
        }

        void SendHandoff(uint16_t room, uint32_t nowMs, EnemyOutbox& out)
        {
            EnemyHandoff h;
            h.room = room;
            Collect(room, h.states);
            if (h.states.empty() && m_lastSampleRoom == room)
                h.states = m_lastSample;
            if (h.states.size() > kMaxBatchEnemies)
                h.states.resize(kMaxBatchEnemies);
            h.seq = m_seq;
            h.timeMs = nowMs;
            h.hitAck = m_lastHitIn;
            Post(out.reliable, EnemyMessage::Handoff, h);
            m_stats.handoffsSent++;
        }

        void ClearRoomState()
        {
            m_remote.clear();
            m_haveRoster = false;
            m_roster = EnemySpawnInfo{};
            m_rosterWantedSince = 0;
            m_rosterMembers.clear();
            m_rosterDirty = false;
            m_deathSent.clear();
            m_lastSample.clear();
            m_lastSampleRoom = kNoRoom;
            m_sentOnce = false;
            m_pendingHits.clear();
        }

        void EnterRoom(uint16_t room, uint32_t nowMs, EnemyApply& apply)
        {
            ClearRoomState();
            if (room == kNoRoom)
            {
                m_mode = RoomMode::None;
                return;
            }
            if (OwnerOf(room) != m_cfg.self)
            {
                m_mode = RoomMode::Puppet;
                return;
            }
            if (PeerRoom() == room)
            {
                // The host entered the guest's room: the guest's units are the truth.
                BeginAwait(room, nowMs, apply);
                return;
            }
            m_mode = RoomMode::Owner; // nobody else has live units here
            m_forceSend = true;
        }

        void SetPuppetMode(uint16_t room, EnemyApply& apply)
        {
            ClearRoomState();
            m_mode = RoomMode::Puppet;
            apply.becamePuppets.push_back(room);
        }

        void BeginAwait(uint16_t room, uint32_t nowMs, EnemyApply& apply)
        {
            m_mode = RoomMode::AwaitingHandoff;
            m_awaitSince = nowMs;
            auto it = m_pendingHandoffs.find(room);
            if (it != m_pendingHandoffs.end() && nowMs - it->second.arrivedMs < kPendingHandoffMs)
            {
                EnemyHandoff h = std::move(it->second.handoff);
                m_pendingHandoffs.erase(it);
                TakeOver(room, &h, nowMs, apply);
            }
        }

        void TakeOver(uint16_t room, const EnemyHandoff* h, uint32_t nowMs, EnemyApply& apply)
        {
            (void)nowMs;
            Takeover t;
            t.room = room;
            t.fromHandoff = h != nullptr;
            uint32_t ack = m_lastBatchHitAck;
            if (h != nullptr)
            {
                t.states = h->states;
                ack = h->hitAck;
            }
            else
                t.states = LastKnown();
            for (const auto& hit : m_unackedHits)
                if (hit.target.room == room && SeqAfter(hit.seq, ack))
                    t.unackedHits.push_back(hit);
            m_stats.hitsReplayed += static_cast<uint32_t>(t.unackedHits.size());
            m_unackedHits.clear();
            std::vector<combat::EnemyHit> queued = std::move(m_pendingHits);
            ClearRoomState();
            for (const auto& s : t.states)
                if (s.Dead())
                    m_deathSent.insert(s.id.Key()); // the peer saw these die
            m_mode = room == kNoRoom ? RoomMode::None : RoomMode::Owner;
            m_rosterDirty = PeerHere();
            m_forceSend = true;
            m_stats.takeovers++;
            apply.takeovers.push_back(std::move(t));
            // Hits the peer sent while we waited: now ours to apply.
            for (const auto& hit : queued)
                AcceptHit(hit, apply);
        }

        static bool SeqAfter(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) > 0; }

        void AcceptHit(const combat::EnemyHit& hit, EnemyApply& apply)
        {
            if (!SeqAfter(hit.seq, m_lastHitIn))
            {
                m_stats.hitsDuplicate++;
                return;
            }
            m_lastHitIn = hit.seq;
            m_stats.hitsApplied++;
            apply.enemyHits.push_back(hit);
        }

        void UpdateOffset(uint32_t ownerTimeMs, uint32_t nowMs)
        {
            int32_t offset = static_cast<int32_t>(nowMs - ownerTimeMs);
            if (!m_haveOffset || offset < m_offset)
                m_offset = offset;
            else if (offset > m_offset)
                m_offset++;
            m_haveOffset = true;
        }

        void PruneAcked(uint32_t ack)
        {
            m_unackedHits.erase(std::remove_if(m_unackedHits.begin(), m_unackedHits.end(),
                                               [&](const combat::EnemyHit& h) { return !SeqAfter(h.seq, ack); }),
                                m_unackedHits.end());
        }

        void MarkDying(Remote& r, const EnemyState& s, EnemyApply& apply)
        {
            if (r.dying)
                return;
            r.dying = true;
            r.deathState = s;
            apply.deaths.push_back(s);
        }

        // At most kMaxBatchEnemies remote enemies (what one room's batch can carry; review finding 4):
        // a new id past that is dropped (nullptr). The roster prunes the ones the owner no longer has.
        Remote* RemoteOf(const EnemyNetId& id)
        {
            auto it = m_remote.find(id.Key());
            if (it == m_remote.end())
            {
                if (m_remote.size() >= kMaxBatchEnemies)
                {
                    m_stats.statesIgnored++;
                    return nullptr;
                }
                it = m_remote.emplace(id.Key(), Remote{}).first;
            }
            it->second.id = id;
            return &it->second;
        }

        // A hand-off for a room the peer just left, kept for our own SetRoom (BeginAwait uses it within
        // kPendingHandoffMs). Bounded: old ones expire, and past kMaxPendingHandoffs the oldest goes.
        void KeepPendingHandoff(EnemyHandoff&& m, uint32_t nowMs)
        {
            for (auto it = m_pendingHandoffs.begin(); it != m_pendingHandoffs.end();)
                it = nowMs - it->second.arrivedMs >= kPendingHandoffMs ? m_pendingHandoffs.erase(it) : std::next(it);
            if (m_pendingHandoffs.size() >= kMaxPendingHandoffs && m_pendingHandoffs.count(m.room) == 0)
            {
                auto oldest = m_pendingHandoffs.begin();
                for (auto it = m_pendingHandoffs.begin(); it != m_pendingHandoffs.end(); ++it)
                    if (static_cast<int32_t>(it->second.arrivedMs - oldest->second.arrivedMs) < 0)
                        oldest = it;
                m_pendingHandoffs.erase(oldest);
            }
            uint16_t room = m.room;
            m_pendingHandoffs[room] = PendingHandoff{std::move(m), nowMs};
        }

        bool Dispatch(uint16_t type, const uint8_t* data, size_t size, uint32_t nowMs, EnemyApply& apply)
        {
            if (IsBatchMessage(type))
            {
                EnemyRoomBatch b;
                if (!Decode(data, size, b) || BatchMessageType(b.part) != type)
                    return false;
                OnBatch(b, nowMs, apply);
                return true;
            }
            switch (type)
            {
            case static_cast<uint16_t>(EnemyMessage::Restart):
            {
                EnemyRestart m;
                if (!Decode(data, size, m))
                    return false;
                OnPeerRestart();
                return true;
            }
            case static_cast<uint16_t>(EnemyMessage::SpawnInfo):
            {
                EnemySpawnInfo m;
                if (!Decode(data, size, m))
                    return false;
                if (m.room == LocalRoom() && m_mode != RoomMode::Owner)
                {
                    m_roster = std::move(m);
                    m_haveRoster = true;
                    m_rosterWantedSince = 0;
                    apply.rosterChanged.push_back(m_roster.room);
                    // Units the owner no longer has: forget their states.
                    std::set<uint32_t> keys;
                    for (const auto& e : m_roster.entries)
                        keys.insert(e.id.Key());
                    for (auto it = m_remote.begin(); it != m_remote.end();)
                        it = keys.count(it->first) ? std::next(it) : m_remote.erase(it);
                }
                return true;
            }
            case static_cast<uint16_t>(EnemyMessage::Handoff):
            {
                EnemyHandoff m;
                if (!Decode(data, size, m))
                    return false;
                PruneAckedFor(m.room, m.hitAck);
                if (m.room == LocalRoom() && m_mode == RoomMode::AwaitingHandoff)
                    TakeOver(m.room, &m, nowMs, apply);
                else if (m_mode != RoomMode::Owner || m.room != LocalRoom())
                    KeepPendingHandoff(std::move(m), nowMs); // before our SetRoom
                return true;
            }
            case static_cast<uint16_t>(EnemyMessage::Died):
            {
                EnemyDied m;
                if (!Decode(data, size, m))
                    return false;
                if (m.state.id.room == LocalRoom() && m_mode != RoomMode::Owner)
                {
                    Remote* r = RemoteOf(m.state.id);
                    if (r == nullptr)
                        return true;
                    // A state newer than this death came in already (the enemy got back up): stale.
                    if (r->haveSeq && SeqAfter(r->lastSeq, m.seq))
                    {
                        m_stats.deathsStale++;
                        return true;
                    }
                    MarkDying(*r, m.state, apply);
                }
                return true;
            }
            case static_cast<uint16_t>(EnemyMessage::SpawnRequest):
            {
                EnemySpawnRequest m;
                if (!Decode(data, size, m))
                    return false;
                if (m.room == LocalRoom() && m_mode == RoomMode::Owner)
                {
                    m_rosterDirty = true;
                    m_forceSend = true;
                }
                return true;
            }
            case static_cast<uint16_t>(combat::CombatMessage::ShotFired):
            {
                combat::ShotFired m;
                if (!combat::Decode(data, size, m))
                    return false;
                int n = m_shots.Accept(m.character, m.counter);
                if (n > 0)
                    apply.shots.push_back(ShotReplay{m, n});
                return true;
            }
            case static_cast<uint16_t>(combat::CombatMessage::EnemyHit):
            {
                combat::EnemyHit m;
                if (!combat::Decode(data, size, m))
                    return false;
                if (m.target.room == LocalRoom() && m_mode == RoomMode::AwaitingHandoff)
                    m_pendingHits.push_back(m);
                else if (RunsAi(m.target.room))
                    AcceptHit(m, apply);
                else
                    m_stats.hitsMisrouted++; // the sender replays it when it takes the room over
                return true;
            }
            case static_cast<uint16_t>(combat::CombatMessage::PlayerHit):
            {
                combat::PlayerHit m;
                if (!combat::Decode(data, size, m))
                    return false;
                if (!SeqAfter(m.seq, m_lastPlayerHitIn))
                {
                    m_stats.playerHitsDuplicate++;
                    return true;
                }
                m_lastPlayerHitIn = m.seq;
                if (m.target == m_cfg.localCharacter)
                {
                    m_stats.playerHitsApplied++;
                    apply.playerHits.push_back(m);
                }
                return true;
            }
            case static_cast<uint16_t>(combat::CombatMessage::Grab):
            {
                combat::GrabEvent m;
                if (!combat::Decode(data, size, m))
                    return false;
                if (!SeqAfter(m.seq, m_lastPlayerHitIn))
                    return true;
                m_lastPlayerHitIn = m.seq;
                if (m.target == m_cfg.localCharacter)
                    apply.grabs.push_back(m);
                return true;
            }
            case static_cast<uint16_t>(combat::CombatMessage::PlayerDied):
            {
                combat::PlayerDied m;
                if (!combat::Decode(data, size, m))
                    return false;
                apply.playerDied.push_back(m);
                return true;
            }
            case static_cast<uint16_t>(combat::CombatMessage::GameOver):
            {
                combat::GameOver m;
                if (!combat::Decode(data, size, m))
                    return false;
                apply.gameOver.push_back(m);
                return true;
            }
            default:
                return IsEnemyMessage(type); // reserved ids: ignored
            }
        }

        // The peer's EnemySync was made anew: its EnemyHit, PlayerHit / Grab, ShotFired and batch seqs start again.
        // Our own seqs go on (a message of ours already on its way to the new one stays older than our next).
        void OnPeerRestart()
        {
            m_lastHitIn = 0;
            m_lastPlayerHitIn = 0;
            m_lastBatchHitAck = 0;
            for (auto& kv : m_remote)
                kv.second.haveSeq = false;
            m_shots.Reset();
            m_stats.restartsReceived++;
        }

        void PruneAckedFor(uint16_t room, uint32_t ack)
        {
            (void)room;
            if (SeqAfter(ack, m_lastBatchHitAck))
                m_lastBatchHitAck = ack;
            PruneAcked(ack);
        }

        void OnBatch(const EnemyRoomBatch& b, uint32_t nowMs, EnemyApply& apply)
        {
            if (b.room != LocalRoom() || m_mode == RoomMode::Owner || m_mode == RoomMode::None)
            {
                m_stats.statesIgnored += static_cast<uint32_t>(b.states.size());
                return;
            }
            PruneAckedFor(b.room, b.hitAck);
            UpdateOffset(b.timeMs, nowMs);
            if (!m_haveRoster || m_roster.version != b.rosterVersion)
            {
                if (m_rosterWantedSince == 0)
                    m_rosterWantedSince = nowMs == 0 ? 1 : nowMs;
            }
            else
                m_rosterWantedSince = 0;
            for (const auto& s : b.states)
            {
                m_stats.statesReceived++;
                Remote* rp = RemoteOf(s.id);
                if (rp == nullptr)
                    continue;
                Remote& r = *rp;
                if (r.haveSeq && !SeqAfter(b.seq, r.lastSeq))
                {
                    m_stats.statesStale++;
                    continue;
                }
                r.haveSeq = true;
                r.lastSeq = b.seq;
                r.Push(b.timeMs, s);
                if (s.Dead())
                    MarkDying(r, s, apply);
                else if (r.dying)
                {
                    // The owner's enemy is alive again (a zombie can get back up after a "kill"
                    // seen in game): the puppet follows its states again.
                    r.dying = false;
                    m_stats.revived++;
                }
            }
        }

        EnemySyncConfig m_cfg;
        Collector m_collect;
        sync::RoomOwnership m_own;
        bool m_spectating[2] = {false, false};
        RoomMode m_mode = RoomMode::None;
        EnemySyncStats m_stats;

        // Owner side.
        uint32_t m_seq = 0;
        uint32_t m_lastSend = 0;
        bool m_sentOnce = false;
        bool m_forceSend = false;
        bool m_rosterDirty = false;
        uint16_t m_rosterVersion = 0;
        std::vector<std::pair<uint32_t, uint8_t>> m_rosterMembers;
        std::set<uint32_t> m_deathSent;
        std::vector<EnemyState> m_lastSample;
        uint16_t m_lastSampleRoom = kNoRoom;
        uint32_t m_lastHitIn = 0;                     // newest EnemyHit applied (acked to the peer)
        std::vector<combat::EnemyHit> m_pendingHits;  // received while awaiting a hand-off

        // Non-owner side.
        std::map<uint32_t, Remote> m_remote;
        EnemySpawnInfo m_roster;
        bool m_haveRoster = false;
        uint32_t m_rosterWantedSince = 0;
        uint32_t m_lastSpawnRequest = 0;
        int32_t m_offset = 0;
        bool m_haveOffset = false;
        uint32_t m_awaitSince = 0;
        std::map<uint16_t, PendingHandoff> m_pendingHandoffs;
        uint32_t m_lastBatchHitAck = 0;
        EnemyHandoff m_reload; // HoldForReload's states (room kNoRoom: none)

        // Combat.
        uint32_t m_hitSeq = 0;
        std::vector<combat::EnemyHit> m_unackedHits;
        uint32_t m_playerHitSeq = 0;
        uint32_t m_lastPlayerHitIn = 0;
        uint16_t m_shotCounter = 0;
        combat::ShotCounter m_shots;
    };
}
