// Co-op M19 (#176): Load Game in step, and the start caption ("The door to safety is shut…") together.
//
// * LoadFollow: the host's Load Game is offered to the guest (LoadGame) as it starts (aInGameStart,
//   mode 1). A guest that can follow acks it; the host then sends the record it is loading at the start
//   caption (CaptionSync below holds it there), the guest loads it, and both sessions start at their
//   first playable frame from the same game with no join freeze (the host's record is the guest's game
//   already). A guest that can't (or no answer) gets the host's record at its first playable frame, as
//   before (the join freeze).
// * CaptionSync: a followed New Game or Load Game shows the start caption on both PCs at the same moment.
//   Each game holds its room start just before the caption opens (sRoomControl's start step, state 0)
//   until both are there: the guest sends CaptionReady, the host answers CaptionGo and opens its caption
//   delayMs later (half the round trip plus the guest's frame), the guest as CaptionGo arrives (the join
//   freeze's handshake). While the caption shows, Esc (or the pad's skip buttons) is a skip vote; it
//   skips only when both voted (the host decides and sends CaptionSkip). The caption isn't skippable in
//   the single-player game, and stays so.
//
// Pure logic, no game access; driven by sync_glue.cpp and story_glue.cpp. Tests: coop_sync_test.

#pragma once

#include "sync_format.h"

#include <cstdint>

namespace enhanced::coop::sync
{
    enum class LoadStage : uint8_t
    {
        None,      // no followed load
        Offered,   // host: LoadGame sent, no answer yet
        Following, // both: the guest loads the host's record at the caption
        Refused,   // host: the guest can't follow; its save record joins it at the first playable frame
    };

    class LoadFollow
    {
    public:
        explicit LoadFollow(Player self = Player::Host) : m_self(self) {}

        LoadStage Stage() const { return m_stage; }
        uint32_t Serial() const { return m_serial; }
        bool RecordSent() const { return m_recordSent; }

        // Host: a Load Game just started here (aInGameStart, mode 1). `serial` is shared with the new
        // game's follow (one counter for the game starts of a session).
        void OnHostLoad(uint32_t serial, Outbox& out)
        {
            if (m_self != Player::Host)
                return;
            m_serial = serial;
            m_stage = LoadStage::Offered;
            m_recordSent = false;
            m_guestReady = false;
            Post(out, SyncMessage::LoadGame, NewGame{serial, 0});
        }

        void OnAck(const NewGameAck& a)
        {
            if (m_self != Player::Host || a.serial != m_serial || m_stage != LoadStage::Offered)
                return;
            m_stage = a.following ? LoadStage::Following : LoadStage::Refused;
        }

        // Host, at the caption: the record went out (once).
        void OnRecordSent() { m_recordSent = true; }

        // Host: the guest's CaptionReady. It sends it at its caption, after it loaded the record: proof the
        // load took (review S4).
        void OnGuestCaptionReady(uint32_t serial)
        {
            if (m_self == Player::Host && serial == m_serial && m_stage == LoadStage::Following && m_recordSent)
                m_guestReady = true;
        }

        // Host, at the first playable frame: true = start the session without a record (the guest loaded
        // the one sent and reached the caption with it). Sent but never confirmed (the guest's load failed,
        // or the caption timed out alone) falls back to the join freeze.
        bool HostStartsWithoutRecord()
        {
            bool follow = m_self == Player::Host && m_stage == LoadStage::Following && m_recordSent && m_guestReady;
            m_stage = LoadStage::None;
            m_recordSent = false;
            m_guestReady = false;
            return follow;
        }

        // Guest: the host's LoadGame. Acks it; true = this game follows (it loads the record that comes).
        bool OnLoadGame(const NewGame& m, bool canFollow, Outbox& out)
        {
            if (m_self != Player::Guest)
                return false;
            m_serial = m.serial;
            m_stage = canFollow ? LoadStage::Following : LoadStage::None;
            Post(out, SyncMessage::LoadGameAck, NewGameAck{m.serial, static_cast<uint8_t>(canFollow ? 1 : 0)});
            return canFollow;
        }

        void Reset()
        {
            m_stage = LoadStage::None;
            m_recordSent = false;
            m_guestReady = false;
        }

    private:
        Player m_self;
        LoadStage m_stage = LoadStage::None;
        uint32_t m_serial = 0;
        bool m_recordSent = false;
        bool m_guestReady = false;
    };

    enum class CaptionStage : uint8_t
    {
        Idle,     // nothing expected: the caption is the game's own
        Expected, // a followed start: this game holds at its caption until the other one is there too
        Holding,  // held before the caption opens
        Showing,  // both captions on screen: the skip vote is open
        Done,     // over (closed, skipped, or released alone)
    };

    // The start caption that just opened here: true = close it at once (no vote). Only a guest's caption in
    // a mid-game join: it loads the host's record (`loadingHostRecord`) while the host is frozen for it
    // (`hostHolds`: its JoinHold came and the load hasn't reported back), and the caption isn't a followed
    // start's (held or shown together, `caption`). A followed New Game or Load Game (no JoinHold: the
    // caption together, skipped by vote) and solo play (no hold) keep theirs.
    inline bool SkipJoinCaption(Player self, bool loadingHostRecord, bool hostHolds, CaptionStage caption)
    {
        bool together = caption == CaptionStage::Expected || caption == CaptionStage::Holding || caption == CaptionStage::Showing;
        return self == Player::Guest && loadingHostRecord && hostHolds && !together;
    }

    struct CaptionOut
    {
        bool release = false; // open the caption now
        bool skip = false;    // close the caption now
        bool send = false;
        SyncMessage type = SyncMessage::CaptionReady;
        JoinSignal message;
        const char* log = nullptr;
    };

    class CaptionSync
    {
    public:
        static constexpr uint64_t kHostTimeoutMs = 60000;  // the guest's load (or its answer) never came
        static constexpr uint64_t kGuestTimeoutMs = 20000; // no CaptionGo after our CaptionReady
        static constexpr uint32_t kMaxDelayMs = 500;

        explicit CaptionSync(Player self = Player::Host) : m_self(self) {}

        CaptionStage Stage() const { return m_stage; }
        uint32_t Serial() const { return m_serial; }
        bool Holding() const { return m_stage == CaptionStage::Holding; }
        bool Showing() const { return m_stage == CaptionStage::Showing; }
        // Esc belongs to the caption (held or shown): not to the opening's vote, nor to the game.
        bool OwnsEsc() const { return m_stage == CaptionStage::Holding || m_stage == CaptionStage::Showing; }
        bool Voted(Player p) const { return p == m_self ? m_localVoted : m_peerVoted; }

        // A followed start (new game or load) with this serial: the other game shows the caption too.
        void Expect(uint32_t serial)
        {
            m_serial = serial;
            m_stage = CaptionStage::Expected;
            m_peerReady = false;
            m_peerDelayMs = 0;
            m_releaseAtMs = 0;
            m_localVoted = m_peerVoted = false;
        }

        // Nothing expected any more (a disconnect, a refused follow, back on the title). A held game opens
        // its caption.
        CaptionOut Reset(const char* why)
        {
            CaptionOut o;
            if (m_stage == CaptionStage::Holding)
            {
                o.release = true;
                o.log = why;
            }
            m_stage = CaptionStage::Idle;
            m_peerReady = false;
            m_releaseAtMs = 0;
            m_localVoted = m_peerVoted = false;
            return o;
        }

        // This game reached its caption (the room start's step before it). Holds when expected.
        // takeInMs (guest): how long a message takes to reach its game logic (about half a frame).
        CaptionOut OnLocalReached(uint64_t now, uint32_t takeInMs)
        {
            CaptionOut o;
            if (m_stage != CaptionStage::Expected)
                return o;
            m_stage = CaptionStage::Holding;
            m_sinceMs = now;
            if (m_self == Player::Guest)
            {
                o.send = true;
                o.type = SyncMessage::CaptionReady;
                o.message.serial = m_serial;
                o.message.delayMs = static_cast<uint16_t>(takeInMs > kMaxDelayMs ? kMaxDelayMs : takeInMs);
                o.log = "at the start caption: holding until the host is there too (ready sent)";
                return o;
            }
            if (m_peerReady)
                return Go(now, o, "at the start caption, the guest is there already: go sent");
            o.log = "at the start caption: holding until the guest is there too";
            return o;
        }

        // The other player's CaptionReady / CaptionGo / CaptionVote / CaptionSkip.
        CaptionOut OnRemote(SyncMessage type, const JoinSignal& m, float rttMs, uint64_t now)
        {
            CaptionOut o;
            if (m.serial != m_serial || m_stage == CaptionStage::Idle || m_stage == CaptionStage::Done)
                return o;
            switch (type)
            {
            case SyncMessage::CaptionReady:
                if (m_self != Player::Host || m_peerReady)
                    return o;
                m_peerReady = true;
                m_peerDelayMs = m.delayMs;
                m_rttMs = rttMs;
                if (m_stage == CaptionStage::Holding && m_releaseAtMs == 0)
                    return Go(now, o, "the guest is at the start caption: go sent");
                return o;
            case SyncMessage::CaptionGo:
                if (m_self != Player::Guest || m_stage != CaptionStage::Holding)
                    return o;
                m_stage = CaptionStage::Showing;
                o.release = true;
                o.log = "the host's go: the start caption opens on both";
                return o;
            case SyncMessage::CaptionVote:
                // Review S9: the guest opens its caption as CaptionGo arrives, the host delayMs later; a
                // vote from that gap counts (the host's own vote can only come once it shows).
                if (m_peerVoted || !(m_stage == CaptionStage::Showing || (m_stage == CaptionStage::Holding && m_releaseAtMs != 0)))
                    return o;
                m_peerVoted = true;
                if (m_self == Player::Host && m_localVoted && m_stage == CaptionStage::Showing)
                    return Skip(o);
                o.log = "the other player votes for skipping the start caption";
                return o;
            case SyncMessage::CaptionSkip:
                if (m_self != Player::Guest || m_stage != CaptionStage::Showing)
                    return o;
                m_stage = CaptionStage::Done;
                o.skip = true;
                o.log = "the start caption skipped by vote (the host's decision)";
                return o;
            default: return o;
            }
        }

        // This player pressed Esc (or a pad skip button) while the caption shows.
        CaptionOut OnLocalVote()
        {
            CaptionOut o;
            if (m_stage != CaptionStage::Showing || m_localVoted)
                return o;
            m_localVoted = true;
            if (m_self == Player::Host && m_peerVoted)
                return Skip(o);
            o.send = true;
            o.type = SyncMessage::CaptionVote;
            o.message.serial = m_serial;
            o.log = m_peerVoted ? "Esc: skip vote for the start caption; the host decides" : "Esc: skip vote for the start caption; skips once the other player votes too";
            return o;
        }

        // The caption closed by itself here (its time ran out): no vote any more.
        void OnClosed()
        {
            if (m_stage == CaptionStage::Showing)
                m_stage = CaptionStage::Done;
        }

        // Every frame: the host's delayed release, and both timeouts.
        CaptionOut Update(uint64_t now)
        {
            CaptionOut o;
            if (m_stage != CaptionStage::Holding)
                return o;
            if (m_self == Player::Host && m_releaseAtMs != 0 && now >= m_releaseAtMs)
            {
                m_stage = CaptionStage::Showing;
                m_releaseAtMs = 0;
                o.release = true;
                o.log = "the start caption opens on both";
            }
            else if (now - m_sinceMs > (m_self == Player::Host ? kHostTimeoutMs : kGuestTimeoutMs))
            {
                m_stage = CaptionStage::Done;
                m_releaseAtMs = 0;
                o.release = true;
                o.log = m_self == Player::Host ? "the guest didn't reach the start caption in 60 s: opening it alone"
                                               : "no go from the host in 20 s: opening the start caption alone";
            }
            return o;
        }

    private:
        CaptionOut Go(uint64_t now, CaptionOut& o, const char* log)
        {
            uint32_t delay = (m_rttMs > 0 ? static_cast<uint32_t>(m_rttMs / 2) : 0) + m_peerDelayMs;
            if (delay > kMaxDelayMs)
                delay = kMaxDelayMs;
            o.send = true;
            o.type = SyncMessage::CaptionGo;
            o.message.serial = m_serial;
            o.message.delayMs = static_cast<uint16_t>(delay);
            o.log = log;
            if (delay == 0)
            {
                m_stage = CaptionStage::Showing;
                o.release = true;
            }
            else
                m_releaseAtMs = now + delay;
            return o;
        }

        CaptionOut Skip(CaptionOut& o)
        {
            m_stage = CaptionStage::Done;
            o.skip = true;
            o.send = true;
            o.type = SyncMessage::CaptionSkip;
            o.message.serial = m_serial;
            o.log = "the start caption skipped by vote (both players)";
            return o;
        }

        Player m_self;
        CaptionStage m_stage = CaptionStage::Idle;
        uint32_t m_serial = 0;
        uint64_t m_sinceMs = 0;
        uint64_t m_releaseAtMs = 0;
        bool m_peerReady = false;
        uint16_t m_peerDelayMs = 0;
        float m_rttMs = 0;
        bool m_localVoted = false;
        bool m_peerVoted = false;
    };
}
