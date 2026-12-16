#pragma once

// Co-op shared state sync, one object per connection: flags, bags, rooms and desync detection
// behind one API for the game glue. Pure (byte buffers in, ops out).
//
// Game glue, every frame on the game thread (in this order):
//   1. GameFrame g = {flags bitset, both bags, both HPs, current room};
//      session.OnLocalFrame(g, nowMs, out)      diff + send local changes, StateHashes every 2 s
//   2. for each received message with IsSyncMessage(type):
//      session.OnMessage(type, payload, nowMs, apply, out)
//      then apply `apply` to the game (flags via sFlagManager::set/raw, bags, node ops, rooms, ...)
//      before the next OnLocalFrame, so the next diff doesn't see them as local changes.
//   3. send every OutMessage in `out` with net::SendReliable, in order.
// On a room change (after the old room was stored into sArrange): session.OnLocalRoom(room, out)
// and handle the returned hand-offs (SendRoomSnapshot for those with snapshot && from == Self()).
// On pickup/drop/node edits of the local game: session.LocalEvent(out, [&](RoomSync& r, Outbox& o) {...}).
// On connect: session.Start(g, out). After a load or hard resync: session.Rebase(g).
//
// Restart marker (SyncRestart, open items day 16 Dec 2026): a session can be made anew on one PC while the other's goes
// on, on the same connection (the guest's Quit to title, then its rejoin). Its first call that can post anything posts
// SyncRestart{0} first; the receiver starts its count of received messages (and the flags' receive seq, the desync
// streaks) again and answers with SyncRestart{1}. Whoever posts a SyncRestart starts its sent count again, and whoever
// receives one its received count, so the counts StateHashes compare (Comparable) match again from the markers on.
// The glue must send `out` in the order it was posted (a marker stays ahead of what follows it).

#include "bag_sync.h"
#include "flag_sync.h"
#include "room_sync.h"
#include "state_hash.h"
#include "sync_format.h"

#include <map>
#include <optional>
#include <vector>

namespace enhanced::coop::sync
{
    struct GameFrame
    {
        const uint8_t* flags = nullptr; // 0x11C bytes
        BagData bags[2];                // Rebecca, Billy
        int32_t hp[2] = {};             // Rebecca, Billy
    };

    struct SyncConfig
    {
        Player self = Player::Host;
        net::Character local = net::Character::Rebecca; // the character this PC controls
        DesyncConfig desync;
        EnemyFlagInRoom enemyFlagInRoom; // see FlagSync
    };

    // What the glue must apply after OnMessage (accumulates over several calls; Clear() it).
    struct SyncApply
    {
        FlagApply flags;
        std::vector<BagWrite> bags;
        std::vector<NodeOp> nodes;
        std::vector<RoomNodes> rooms;       // ArrangeView::ApplyRoom (rebuild the room if we are in it)
        std::vector<Handoff> handoffs;      // from the peer's room changes (snapshot && from == Self(): send ours)
        std::vector<std::pair<uint8_t, int32_t>> hp; // (character, life) to set
        std::optional<std::vector<uint8_t>> saveRecord; // hard resync record received (guest)
        bool saveRequested = false;         // host: capture a save record and call SendSave
        std::vector<RejectedProposal> rejectedProposals; // for the log (what was done is in outcome)
        std::vector<BagUndo> bagUndos;      // after `bags`: remove/add in our own bag (GetItem; floor if full)
        uint8_t peerRestart = 0;            // SyncRestart received: 1 a new session there (answered), 2 the answer (for the log)

        bool Empty() const
        {
            return flags.ops.empty() && bags.empty() && nodes.empty() && rooms.empty() && handoffs.empty() &&
                   hp.empty() && !saveRecord && !saveRequested && rejectedProposals.empty() && bagUndos.empty() && peerRestart == 0;
        }
        void Clear() { *this = SyncApply{}; }
    };

    struct SyncStats
    {
        uint32_t sent = 0;     // sync messages sent (StateHashes excluded)
        uint32_t received = 0; // sync messages received (StateHashes excluded)
        uint32_t malformed = 0;
        uint32_t blocksSent = 0;
        uint32_t blocksReceived = 0;
        uint32_t requestsSent = 0;
        uint32_t blocksRefused = 0; // well formed, but not from the block's authority (dropped)
        uint32_t restartsSent = 0;     // SyncRestart posted (ours, and answers)
        uint32_t restartsReceived = 0; // SyncRestart received
    };

    class SyncSession
    {
    public:
        explicit SyncSession(const SyncConfig& config)
            : m_config(config), m_flags(config.self), m_bags(config.local), m_rooms(config.self), m_desync(config.desync)
        {
        }

        Player Self() const { return m_config.self; }
        // The players swapped characters (swap.h): the bags' owners flip with them. False (nothing changed) while a
        // bag change is in flight.
        bool SwapLocalCharacter()
        {
            if (!m_bags.SwapOwner())
                return false;
            m_config.local = m_config.local == net::Character::Billy ? net::Character::Rebecca : net::Character::Billy;
            return true;
        }
        FlagSync& Flags() { return m_flags; }
        const FlagSync& Flags() const { return m_flags; }
        BagSync& Bags() { return m_bags; }
        const BagSync& Bags() const { return m_bags; }
        RoomSync& Rooms() { return m_rooms; }
        const RoomSync& Rooms() const { return m_rooms; }
        const DesyncDetector& Desync() const { return m_desync; }
        const SyncStats& Stats() const { return m_stats; }

        // The game's sArrange (or a test buffer). Needed for room hashes, snapshots and claims.
        void SetArrange(ArrangeView* view) { m_view = view; }

        // Connected: adopt the current state; the host sends its flags; both send their bag.
        void Start(const GameFrame& g, Outbox& out)
        {
            Rebase(g);
            Begin(out);
            size_t before = out.size();
            if (Self() == Player::Host)
                Post(out, SyncMessage::FlagFull, m_flags.MakeFull());
            m_bags.SendOwned(out);
            Count(out, before);
        }

        // Adopts the game's state as seen without sending (after a load / hard resync).
        void Rebase(const GameFrame& g)
        {
            m_flags.Reset(g.flags);
            m_bags.Reset(g.bags);
            m_hp[0] = g.hp[0];
            m_hp[1] = g.hp[1];
        }

        // hashes = false: no state hashes this frame (the glue: this PC's room changes in it). Our own room is updated
        // after this (OnLocalRoom), so the room just entered, with the units its load spawned, would be hashed as a room
        // nobody is in, against the other PC's stored copy: one unconfirmed mismatch per room entered (resync audit).
        void OnLocalFrame(const GameFrame& g, uint64_t nowMs, Outbox& out, bool hashes = true)
        {
            Begin(out);
            size_t before = out.size();
            m_flags.OnLocalFrame(g.flags, out);
            m_bags.OnLocalFrame(g.bags, out);
            m_hp[0] = g.hp[0];
            m_hp[1] = g.hp[1];
            Count(out, before);
            if (hashes && m_desync.Due(nowMs))
            {
                auto h = Local();
                StateHashes s;
                s.sentCount = h.sentCount;
                s.recvCount = h.recvCount;
                s.flags = h.flags;
                s.bag[0] = h.bag[0];
                s.bag[1] = h.bag[1];
                s.hp[0] = h.hp[0];
                s.hp[1] = h.hp[1];
                s.rooms = std::move(h.rooms);
                Post(out, SyncMessage::StateHashes, s);
            }
        }

        std::vector<Handoff> OnLocalRoom(uint16_t room, Outbox& out)
        {
            Begin(out);
            size_t before = out.size();
            auto h = m_rooms.OnLocalRoom(room, out);
            Count(out, before);
            return h;
        }

        void SendRoomSnapshot(uint16_t room, Outbox& out, RoomNodesReason reason = RoomNodesReason::Handoff)
        {
            if (m_view == nullptr)
                return;
            Begin(out);
            size_t before = out.size();
            m_rooms.SendSnapshot(*m_view, room, reason, out);
            Count(out, before);
        }

        // Host: requests for the save record are dropped for the cooldown from `nowMs` (#176: from the
        // join's resume: a guest on its title asks for the record when it sees our room, which can cross
        // the join record already on its way; the ask then waits out the join freeze in the inbox).
        void HoldSaveRequests(uint64_t nowMs) { m_blockSent[BlockKey(BlockId{BlockKind::Save, 0, 0})] = nowMs; }

        // Host: a captured save record for a hard resync (after saveRequested, or on join).
        void SendSave(const uint8_t* record, size_t size, Outbox& out)
        {
            Begin(out);
            ResyncBlock b;
            b.block = BlockId{BlockKind::Save, 0, 0};
            b.payload.assign(record, record + size);
            PostCounted(out, SyncMessage::ResyncBlock, b);
            m_stats.blocksSent++;
        }

        // Local node events: session.LocalEvent(out, [&](RoomSync& r, Outbox& o) { r.OnLocalPickup(..., o); });
        // (wrapped so they are counted for the quiescence rule).
        template <class F>
        void LocalEvent(Outbox& out, F&& f)
        {
            Begin(out);
            size_t before = out.size();
            f(m_rooms, out);
            Count(out, before);
        }

        // One received sync message. Returns false if it wasn't one or was malformed.
        bool OnMessage(uint16_t type, const std::vector<uint8_t>& payload, uint64_t nowMs, SyncApply& apply, Outbox& out)
        {
            if (!IsSyncMessage(type))
                return false;
            auto kind = static_cast<SyncMessage>(type);
            // A new session here answers the peer's marker with its own answer (below); anything else it
            // receives first goes after its own marker.
            if (kind != SyncMessage::Restart)
                Begin(out);
            if (Counted(type))
                m_stats.received++;
            size_t before = out.size();
            bool ok = Dispatch(kind, payload, nowMs, apply, out);
            Count(out, before);
            if (!ok)
                m_stats.malformed++;
            return ok;
        }

        // Which PC is authoritative for a block.
        Player Authority(const BlockId& b) const
        {
            switch (b.kind)
            {
            case BlockKind::Bag:
            case BlockKind::Hp:
                return b.index == static_cast<uint8_t>(m_config.local) ? Self() : Other(Self());
            case BlockKind::Room:
                return m_rooms.Ownership().Owner(b.room);
            default:
                return Player::Host;
            }
        }

        LocalHashes Local() const
        {
            LocalHashes h;
            h.sentCount = m_stats.sent;
            h.recvCount = m_stats.received;
            h.flags = m_flags.Hash();
            h.bag[0] = m_bags.Hash(0);
            h.bag[1] = m_bags.Hash(1);
            h.hp[0] = m_hp[0];
            h.hp[1] = m_hp[1];
            if (m_view != nullptr && m_view->Valid())
                h.rooms = m_view->RoomHashes(m_rooms.Ownership().RoomOf(Player::Host), m_rooms.Ownership().RoomOf(Player::Guest));
            return h;
        }

    private:
        bool Dispatch(SyncMessage kind, const std::vector<uint8_t>& payload, uint64_t nowMs, SyncApply& apply, Outbox& out)
        {
            switch (kind)
            {
            case SyncMessage::Restart:
            {
                SyncRestart m;
                if (!Decode(payload, m))
                    return false;
                // Every counted message the peer posted before this is behind us (ordered channel).
                m_stats.received = 0;
                m_stats.restartsReceived++;
                m_flags.OnPeerRestart();
                m_desync.ResetStreaks();
                apply.peerRestart = static_cast<uint8_t>(m.reply == 0 ? 1 : 2);
                if (m.reply == 0)
                    PostRestart(out, 1); // also our own marker when this session is new too
                return true;
            }
            case SyncMessage::FlagDelta:
            {
                FlagDelta d;
                if (!Decode(payload, d))
                    return false;
                Merge(apply.flags, m_flags.OnDelta(d, m_config.enemyFlagInRoom));
                return true;
            }
            case SyncMessage::FlagFull:
            {
                FlagFull f;
                if (!Decode(payload, f))
                    return false;
                Merge(apply.flags, m_flags.OnFull(f, m_config.enemyFlagInRoom));
                return true;
            }
            case SyncMessage::BagState:
            {
                BagState s;
                if (!Decode(payload, s))
                    return false;
                if (auto w = m_bags.OnState(s, out))
                    apply.bags.push_back(*w);
                TakeBagReports(apply);
                return true;
            }
            case SyncMessage::BagProposal:
            {
                BagProposal p;
                if (!Decode(payload, p))
                    return false;
                if (auto w = m_bags.OnProposal(p, out))
                    apply.bags.push_back(*w);
                return true;
            }
            case SyncMessage::RoomNodes:
            {
                RoomNodes r;
                if (!Decode(payload, r))
                    return false;
                apply.rooms.push_back(std::move(r));
                return true;
            }
            case SyncMessage::NodeEvent:
            {
                NodeEvent e;
                if (!Decode(payload, e))
                    return false;
                static const ArrangeView kNone(nullptr, 0);
                for (auto& op : m_rooms.OnNodeEvent(e, m_view ? *m_view : kNone, out))
                    apply.nodes.push_back(op);
                return true;
            }
            case SyncMessage::PlayerRoom:
            {
                PlayerRoom p;
                if (!Decode(payload, p))
                    return false;
                for (auto& h : m_rooms.OnPlayerRoom(p))
                    apply.handoffs.push_back(h);
                return true;
            }
            case SyncMessage::StateHashes:
            {
                StateHashes s;
                if (!Decode(payload, s))
                    return false;
                auto blocks = m_desync.OnHashes(s, Local(), nowMs);
                Resync(blocks, nowMs, apply, out);
                return true;
            }
            case SyncMessage::ResyncRequest:
            {
                ResyncRequest q;
                if (!Decode(payload, q))
                    return false;
                for (const auto& b : q.blocks)
                    if (Authority(b) == Self())
                        SendBlock(b, nowMs, apply, out);
                return true;
            }
            case SyncMessage::ResyncBlock:
            {
                ResyncBlock b;
                if (!Decode(payload, b))
                    return false;
                m_stats.blocksReceived++;
                return ApplyBlock(b, apply, out);
            }
            default:
                // The other messages go to their own handlers (the caller routes them).
                return false;
            }
        }

        void Resync(const std::vector<BlockId>& blocks, uint64_t nowMs, SyncApply& apply, Outbox& out)
        {
            ResyncRequest q;
            for (const auto& b : blocks)
            {
                if (Authority(b) == Self())
                    SendBlock(b, nowMs, apply, out);
                else
                    q.blocks.push_back(b);
            }
            if (!q.blocks.empty())
            {
                Post(out, SyncMessage::ResyncRequest, q);
                m_stats.requestsSent++;
            }
        }

        // Both PCs see the same mismatch, so the authority usually gets a request for a block it
        // has just sent on its own: a block is sent at most once per cooldown.
        static uint32_t BlockKey(const BlockId& id)
        {
            return (static_cast<uint32_t>(id.kind) << 24) | (static_cast<uint32_t>(id.index) << 16) | id.room;
        }

        void SendBlock(const BlockId& id, uint64_t nowMs, SyncApply& apply, Outbox& out)
        {
            uint32_t key = BlockKey(id);
            auto last = m_blockSent.find(key);
            if (last != m_blockSent.end() && nowMs - last->second < m_config.desync.cooldownMs)
                return;
            m_blockSent[key] = nowMs;
            ResyncBlock b;
            b.block = id;
            switch (id.kind)
            {
            case BlockKind::Flags:
                b.payload = Encode(m_flags.MakeFull());
                break;
            case BlockKind::Bag:
                b.payload = Encode(m_bags.MakeState(id.index));
                break;
            case BlockKind::Room:
                if (m_view == nullptr || !m_view->Valid())
                    return;
                b.payload = Encode(m_view->Snapshot(id.room, RoomNodesReason::Resync));
                break;
            case BlockKind::Hp:
            {
                b.payload.assign(4, 0);
                net::Writer hw(b.payload.data(), 4);
                hw.U32(static_cast<uint32_t>(m_hp[id.index & 1]));
                break;
            }
            case BlockKind::Save:
                apply.saveRequested = true; // the glue captures and calls SendSave
                return;
            }
            Post(out, SyncMessage::ResyncBlock, b);
            m_stats.blocksSent++;
        }

        void TakeBagReports(SyncApply& apply)
        {
            for (auto& r : m_bags.TakeRejected())
                apply.rejectedProposals.push_back(std::move(r));
            for (auto& u : m_bags.TakeUndos())
                apply.bagUndos.push_back(std::move(u));
        }

        bool ApplyBlock(const ResyncBlock& b, SyncApply& apply, Outbox& out)
        {
            // Only the block's authority sends it (review finding 7): a block about our own bag or HP,
            // a room we own, or (to the host) flags or a save record is dropped. Well formed, so not
            // counted as malformed.
            if (Authority(b.block) != Other(Self()))
            {
                m_stats.blocksRefused++;
                return true;
            }
            switch (b.block.kind)
            {
            case BlockKind::Flags:
            {
                FlagFull f;
                if (!Decode(b.payload, f))
                    return false;
                Merge(apply.flags, m_flags.OnFull(f, m_config.enemyFlagInRoom));
                return true;
            }
            case BlockKind::Bag:
            {
                BagState s;
                if (!Decode(b.payload, s))
                    return false;
                if (auto w = m_bags.OnResync(s, out))
                    apply.bags.push_back(*w);
                TakeBagReports(apply);
                return true;
            }
            case BlockKind::Room:
            {
                RoomNodes r;
                if (!Decode(b.payload, r))
                    return false;
                apply.rooms.push_back(std::move(r));
                return true;
            }
            case BlockKind::Hp:
            {
                if (b.payload.size() != 4)
                    return false;
                net::Reader r(b.payload.data(), 4);
                int32_t hp = static_cast<int32_t>(r.U32());
                m_hp[b.block.index & 1] = hp;
                apply.hp.emplace_back(static_cast<uint8_t>(b.block.index & 1), hp);
                return true;
            }
            case BlockKind::Save:
                apply.saveRecord = b.payload;
                return true;
            }
            return false;
        }

        static void Merge(FlagApply& into, FlagApply&& from)
        {
            into.ops.insert(into.ops.end(), from.ops.begin(), from.ops.end());
            into.bgmRefresh = into.bgmRefresh || from.bgmRefresh;
        }

        template <class T>
        void PostCounted(Outbox& out, SyncMessage type, const T& m)
        {
            Post(out, type, m);
            m_stats.sent++;
        }

        // The quiescence counts leave out StateHashes (they carry the counts) and SyncRestart (it resets them).
        static bool Counted(uint16_t type)
        {
            return type != static_cast<uint16_t>(SyncMessage::StateHashes) && type != static_cast<uint16_t>(SyncMessage::Restart);
        }

        // Counts messages appended since `before`.
        void Count(const Outbox& out, size_t before)
        {
            for (size_t i = before; i < out.size(); i++)
                if (Counted(out[i].type))
                    m_stats.sent++;
        }

        // The marker of a new session, ahead of its first message (see the top of this file).
        void Begin(Outbox& out)
        {
            if (!m_begun)
                PostRestart(out, 0);
        }
        void PostRestart(Outbox& out, uint8_t reply)
        {
            Post(out, SyncMessage::Restart, SyncRestart{reply});
            m_begun = true;
            m_stats.sent = 0;
            m_stats.restartsSent++;
        }

        SyncConfig m_config;
        FlagSync m_flags;
        BagSync m_bags;
        RoomSync m_rooms;
        DesyncDetector m_desync;
        ArrangeView* m_view = nullptr;
        int32_t m_hp[2] = {};
        std::map<uint32_t, uint64_t> m_blockSent; // block key -> last ResyncBlock time
        SyncStats m_stats;
        bool m_begun = false; // our SyncRestart is posted
    };
}
