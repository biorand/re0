#pragma once

// Co-op room state sync: sArrange node lists, floor-item events and room ownership. Pure: the
// arrange object is a byte buffer (ArrangeView) and free-list maintenance is delegated to the glue.
//
// sArrange (*0xDCC010, Jan 28 2025): node i at +0x28 + i * 0x5C (0x4E8 nodes; loctbl slots below
// the dynamic threshold, 1000 by default, dynamic ones above), room list heads i32[175] at
// +0x24CE8 (lists sorted by slot), free lists at +0x24FA4 / +0x24FA8 (managed by the glue through
// FreeList, since the allocator 0x40FB10 owns their format). Node: +0x00 i32 next (-1 end),
// +0x04 i32 room (-1 free), +0x08 record (+0x0C record type: 0 = removed pickup).
//
// Ownership (RoomOwnership): the host owns a room both players are in and every room nobody is
// in; otherwise the player in it owns it. The owner's PC runs the room (enemies, allocation of
// dynamic nodes for drops). When a PC owned a room and either leaves it or stops owning it, it sends
// the room's node list (RoomNodes, reason Handoff) so the peer has the state the room was left in.
//
// Events (NodeEvent):
//  * Pickup by the owner: a fact, the peer removes the node too.
//  * Pickup by the non-owner (both players in the host's room): a claim, applied locally at once.
//    The owner accepts it if the item is still there; otherwise it answers PickupRejected and the
//    claimer's glue takes the item back out of the bag (UndoPickup).
//  * Drop by the owner: Drop(slot, node). Drop by the non-owner: its game already allocated a
//    local slot; it sends DropRequest(local slot, node) and the owner allocates the real slot and
//    answers Drop(slot, tempSlot = local slot, node). The requester moves the node (MoveNode).
//  * Update / Free: other node changes the owner makes (partial pickups, script items).

#include "state_hash.h"
#include "sync_format.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace enhanced::coop::sync
{
    // ---- sArrange buffer view -----------------------------------------------------------------

    inline constexpr size_t kArrangeNodeBase = 0x28;
    inline constexpr size_t kArrangeRoomHeads = 0x24CE8;
    inline constexpr size_t kArrangeSize = 0x24FC0; // through the last-rooms fields at +0x24FB0..+0x24FBC
    inline constexpr uint16_t kArrangeNodes = 0x4E8;
    inline constexpr uint16_t kDefaultFirstDynamicSlot = 1000;
    inline constexpr size_t kNodeNext = 0x00;
    inline constexpr size_t kNodeRoom = 0x04;
    inline constexpr size_t kNodeRecordType = 0x0C;

    // The glue's free-list hooks: Take removes a free slot from its free list (it is about to be
    // used), Release puts a slot back.
    struct FreeList
    {
        std::function<void(uint16_t slot)> take;
        std::function<void(uint16_t slot)> release;
    };

    inline int32_t LoadI32(const uint8_t* p)
    {
        uint32_t v = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                     (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
        return static_cast<int32_t>(v);
    }
    inline void StoreI32(uint8_t* p, int32_t value)
    {
        auto v = static_cast<uint32_t>(value);
        p[0] = static_cast<uint8_t>(v);
        p[1] = static_cast<uint8_t>(v >> 8);
        p[2] = static_cast<uint8_t>(v >> 16);
        p[3] = static_cast<uint8_t>(v >> 24);
    }

    class ArrangeView
    {
    public:
        ArrangeView(uint8_t* base, size_t size, uint16_t firstDynamicSlot = kDefaultFirstDynamicSlot)
            : m_base(size >= kArrangeSize ? base : nullptr), m_firstDynamic(firstDynamicSlot)
        {
        }

        bool Valid() const { return m_base != nullptr; }
        uint16_t FirstDynamicSlot() const { return m_firstDynamic; }

        uint8_t* NodePtr(uint16_t slot) const { return m_base + kArrangeNodeBase + slot * kNodeSize; }
        int32_t Head(uint16_t room) const { return LoadI32(m_base + kArrangeRoomHeads + room * 4); }
        void SetHead(uint16_t room, int32_t slot) { StoreI32(m_base + kArrangeRoomHeads + room * 4, slot); }
        int32_t Next(uint16_t slot) const { return LoadI32(NodePtr(slot) + kNodeNext); }
        int32_t NodeRoom(uint16_t slot) const { return LoadI32(NodePtr(slot) + kNodeRoom); }

        // The room's list (slot order, as the game keeps it).
        std::vector<uint16_t> Slots(uint16_t room) const
        {
            std::vector<uint16_t> slots;
            if (room >= kRoomCount)
                return slots; // the room table has kRoomCount heads
            int32_t s = Head(room);
            while (s >= 0 && s < kArrangeNodes && slots.size() < kArrangeNodes)
            {
                slots.push_back(static_cast<uint16_t>(s));
                s = Next(static_cast<uint16_t>(s));
            }
            return slots;
        }

        RoomNodes Snapshot(uint16_t room, RoomNodesReason reason = RoomNodesReason::Handoff) const
        {
            RoomNodes r;
            r.room = room;
            r.reason = reason;
            auto slots = Slots(room);
            std::sort(slots.begin(), slots.end());
            for (auto s : slots)
            {
                RoomNodeEntry e;
                e.slot = s;
                std::memcpy(e.node.bytes.data(), NodePtr(s), kNodeSize);
                StoreI32(e.node.bytes.data() + kNodeNext, -1); // links are rebuilt by the receiver
                r.nodes.push_back(e);
            }
            return r;
        }

        uint64_t HashOf(uint16_t room) const { return HashRoom(Snapshot(room)); }

        // Hashes of the non-empty rooms, except `skipA`/`skipB` (the players' rooms).
        std::vector<RoomHash> RoomHashes(uint16_t skipA, uint16_t skipB) const
        {
            std::vector<RoomHash> out;
            for (uint16_t room = 0; room < kRoomCount; room++)
                if (room != skipA && room != skipB && Head(room) >= 0)
                    out.push_back(RoomHash{room, HashOf(room)});
            return out;
        }

        // Makes the room's list exactly `r`: frees nodes not in it, takes/relinks the others.
        void ApplyRoom(const RoomNodes& r, const FreeList& free)
        {
            for (auto s : Slots(r.room))
            {
                bool keep = std::any_of(r.nodes.begin(), r.nodes.end(), [&](const RoomNodeEntry& e) { return e.slot == s; });
                if (!keep)
                    FreeNode(r.room, s, free);
            }
            for (const auto& e : r.nodes)
                WriteNode(r.room, e.slot, e.node, free);
        }

        // Puts `node` at `slot` in `room`'s list (taking it off the free list or out of another
        // room's list first).
        void WriteNode(uint16_t room, uint16_t slot, const Node& node, const FreeList& free)
        {
            int32_t current = NodeRoom(slot);
            if (current != room)
            {
                if (current < 0)
                {
                    if (free.take)
                        free.take(slot);
                }
                else if (current < kRoomCount)
                    Unlink(static_cast<uint16_t>(current), slot);
                std::memcpy(NodePtr(slot), node.bytes.data(), kNodeSize);
                StoreI32(NodePtr(slot) + kNodeRoom, room);
                Link(room, slot);
            }
            else
            {
                int32_t next = Next(slot);
                std::memcpy(NodePtr(slot), node.bytes.data(), kNodeSize);
                StoreI32(NodePtr(slot) + kNodeNext, next);
                StoreI32(NodePtr(slot) + kNodeRoom, room);
            }
        }

        void FreeNode(uint16_t room, uint16_t slot, const FreeList& free)
        {
            if (NodeRoom(slot) != room)
                return;
            Unlink(room, slot);
            StoreI32(NodePtr(slot) + kNodeNext, -1);
            StoreI32(NodePtr(slot) + kNodeRoom, -1);
            if (free.release)
                free.release(slot);
        }

        // What 0x4DE730 does to the node when no unit is loaded: a loctbl record gets type 0, a
        // dynamic (dropped) node is freed.
        void RemovePickup(uint16_t room, uint16_t slot, const FreeList& free)
        {
            if (NodeRoom(slot) != room)
                return;
            if (slot < m_firstDynamic)
                StoreI32(NodePtr(slot) + kNodeRecordType, 0);
            else
                FreeNode(room, slot, free);
        }

        // Moves the node at `slot` out of its room's list into `room`'s (slot order), as the game
        // does for a player who changes rooms. Its contents stay. False (nothing changed) for a
        // free node, a room out of range or a node already in `room`.
        bool MoveToRoom(uint16_t slot, uint16_t room)
        {
            if (slot >= kArrangeNodes || room >= kRoomCount)
                return false;
            int32_t current = NodeRoom(slot);
            if (current < 0 || current >= kRoomCount || current == room)
                return false;
            Unlink(static_cast<uint16_t>(current), slot);
            StoreI32(NodePtr(slot) + kNodeRoom, room);
            Link(room, slot);
            return true;
        }

        // The pickup at (room, slot) is still there.
        bool HasItem(uint16_t room, uint16_t slot) const
        {
            return NodeRoom(slot) == room && LoadI32(NodePtr(slot) + kNodeRecordType) != 0;
        }

    private:
        void Unlink(uint16_t room, uint16_t slot)
        {
            int32_t prev = -1;
            int32_t s = Head(room);
            for (size_t guard = 0; s >= 0 && s < kArrangeNodes && guard < kArrangeNodes; guard++)
            {
                if (s == slot)
                {
                    int32_t next = Next(slot);
                    if (prev < 0)
                        SetHead(room, next);
                    else
                        StoreI32(NodePtr(static_cast<uint16_t>(prev)) + kNodeNext, next);
                    return;
                }
                prev = s;
                s = Next(static_cast<uint16_t>(s));
            }
        }

        // Inserts in slot order (0x4129A0 keeps the lists sorted).
        void Link(uint16_t room, uint16_t slot)
        {
            int32_t prev = -1;
            int32_t s = Head(room);
            for (size_t guard = 0; s >= 0 && s < slot && guard < kArrangeNodes; guard++)
            {
                prev = s;
                s = Next(static_cast<uint16_t>(s));
            }
            StoreI32(NodePtr(slot) + kNodeNext, s);
            if (prev < 0)
                SetHead(room, slot);
            else
                StoreI32(NodePtr(static_cast<uint16_t>(prev)) + kNodeNext, slot);
        }

        uint8_t* m_base;
        uint16_t m_firstDynamic;
    };

    // ---- Room ownership -----------------------------------------------------------------------

    struct Handoff
    {
        uint16_t room = 0;
        Player from = Player::Host; // owner before
        Player to = Player::Host;   // owner after
        bool snapshot = false;      // `from` must send RoomNodes(room) (it left the room or lost it)
    };

    class RoomOwnership
    {
    public:
        uint16_t RoomOf(Player p) const { return m_room[static_cast<int>(p)]; }

        Player Owner(uint16_t room) const
        {
            if (room == RoomOf(Player::Guest) && room != RoomOf(Player::Host))
                return Player::Guest;
            return Player::Host;
        }

        // Player `p` is now in `room` (kNoRoom: loading / none). Returns the rooms whose owner
        // changed or that need a hand-off snapshot.
        std::vector<Handoff> SetRoom(Player p, uint16_t room)
        {
            std::vector<Handoff> out;
            uint16_t old = RoomOf(p);
            if (old == room)
                return out;
            uint16_t affected[3] = {old, room, RoomOf(Other(p))};
            Player before[3];
            for (int i = 0; i < 3; i++)
                before[i] = Owner(affected[i]);
            m_room[static_cast<int>(p)] = room;
            for (int i = 0; i < 3; i++)
            {
                uint16_t r = affected[i];
                if (r == kNoRoom || std::find(affected, affected + i, r) != affected + i)
                    continue;
                Handoff h{r, before[i], Owner(r), false};
                bool ownerLeft = h.from == p && r == old;
                h.snapshot = ownerLeft || h.from != h.to;
                if (h.snapshot)
                    out.push_back(h);
            }
            return out;
        }

    private:
        uint16_t m_room[2] = {kNoRoom, kNoRoom};
    };

    // ---- Room sync ----------------------------------------------------------------------------

    enum class NodeOpKind : uint8_t
    {
        RemovePickup,    // a unit with arrangeSlot == slot loaded: 0x4DE730(unit); else ArrangeView::RemovePickup
        WriteNode,       // ArrangeView::WriteNode (and refresh a loaded unit)
        FreeNode,        // ArrangeView::FreeNode (and delete a loaded unit)
        AllocateForPeer, // owner: allocate a dynamic node in `room` for `node`, then RoomSync::ConfirmPeerDrop
        MoveNode,        // our dropped node at `fromSlot` is really `slot`: write `node` there, free
                         // `fromSlot` if `freeFrom`, repoint the unit's arrangeSlot (unit +0xFF0)
        UndoPickup,      // our pickup was refused: remove `item` x `amount` from our bag
    };

    struct NodeOp
    {
        NodeOpKind kind = NodeOpKind::WriteNode;
        uint16_t room = 0;
        uint16_t slot = 0;
        uint16_t fromSlot = kNoSlot;
        bool freeFrom = false;
        int32_t item = 0;
        int32_t amount = 0;
        Node node;
    };

    class RoomSync
    {
    public:
        explicit RoomSync(Player self) : m_self(self) {}

        Player Self() const { return m_self; }
        const RoomOwnership& Ownership() const { return m_owners; }
        bool Owns(uint16_t room) const { return m_owners.Owner(room) == m_self; }

        // Our player entered `room` (after the game stored the room it left into sArrange). Sends
        // PlayerRoom. For each returned hand-off with snapshot && from == self, the glue calls
        // SendSnapshot (if we are still in that room, after saving its live units with 0x412C30).
        std::vector<Handoff> OnLocalRoom(uint16_t room, Outbox& out)
        {
            auto h = m_owners.SetRoom(m_self, room);
            if (room != m_lastSentRoom)
            {
                m_lastSentRoom = room;
                Post(out, SyncMessage::PlayerRoom, PlayerRoom{room, ++m_roomSeq});
            }
            return h;
        }

        std::vector<Handoff> OnPlayerRoom(const PlayerRoom& m) { return m_owners.SetRoom(Other(m_self), m.room); }

        void SendSnapshot(const ArrangeView& view, uint16_t room, RoomNodesReason reason, Outbox& out) const
        {
            if (view.Valid() && room < kRoomCount)
                Post(out, SyncMessage::RoomNodes, view.Snapshot(room, reason));
        }

        // ---- local events (the game already changed its own sArrange) ----

        void OnLocalPickup(uint16_t room, uint16_t slot, int32_t item, int32_t amount, Outbox& out)
        {
            NodeEvent e;
            e.room = room;
            e.slot = slot;
            e.kind = NodeEventKind::Pickup;
            e.item = item;
            e.amount = amount;
            Post(out, SyncMessage::NodeEvent, e);
        }

        void OnLocalDrop(uint16_t room, uint16_t slot, const Node& node, int32_t item, int32_t amount, Outbox& out)
        {
            NodeEvent e;
            e.room = room;
            e.slot = slot;
            e.item = item;
            e.amount = amount;
            e.node = node;
            if (Owns(room))
                e.kind = NodeEventKind::Drop;
            else
            {
                e.kind = NodeEventKind::DropRequest;
                m_tempSlots[Key(room, slot)] = false;
            }
            Post(out, SyncMessage::NodeEvent, e);
        }

        void OnLocalUpdate(uint16_t room, uint16_t slot, const Node& node, Outbox& out)
        {
            NodeEvent e;
            e.room = room;
            e.slot = slot;
            e.kind = NodeEventKind::Update;
            e.node = node;
            Post(out, SyncMessage::NodeEvent, e);
        }

        void OnLocalFree(uint16_t room, uint16_t slot, Outbox& out)
        {
            NodeEvent e;
            e.room = room;
            e.slot = slot;
            e.kind = NodeEventKind::Free;
            Post(out, SyncMessage::NodeEvent, e);
        }

        // Owner, after AllocateForPeer: the node now lives at `slot`.
        void ConfirmPeerDrop(uint16_t room, uint16_t slot, uint16_t tempSlot, const Node& node, Outbox& out)
        {
            NodeEvent e;
            e.room = room;
            e.slot = slot;
            e.kind = NodeEventKind::Drop;
            e.tempSlot = tempSlot;
            e.node = node;
            Post(out, SyncMessage::NodeEvent, e);
        }

        // ---- remote events ----

        std::vector<NodeOp> OnNodeEvent(const NodeEvent& e, const ArrangeView& view, Outbox& out)
        {
            std::vector<NodeOp> ops;
            NodeOp op;
            op.room = e.room;
            op.slot = e.slot;
            op.item = e.item;
            op.amount = e.amount;
            op.node = e.node;
            switch (e.kind)
            {
            case NodeEventKind::Pickup:
                if (Owns(e.room) && view.Valid() && !view.HasItem(e.room, e.slot))
                {
                    NodeEvent no = e;
                    no.kind = NodeEventKind::PickupRejected;
                    Post(out, SyncMessage::NodeEvent, no);
                    break;
                }
                op.kind = NodeOpKind::RemovePickup;
                ops.push_back(op);
                break;
            case NodeEventKind::PickupRejected:
                op.kind = NodeOpKind::UndoPickup;
                ops.push_back(op);
                break;
            case NodeEventKind::Drop:
                if (e.tempSlot != kNoSlot)
                {
                    auto it = m_tempSlots.find(Key(e.room, e.tempSlot));
                    // Only an answer to one of our own pending requests may move or free one of
                    // our nodes; a late or duplicate answer is written to its slot and nothing else.
                    if (it == m_tempSlots.end())
                    {
                        MarkWritten(e.room, e.slot);
                        op.kind = NodeOpKind::WriteNode;
                        ops.push_back(op);
                        break;
                    }
                    bool clobbered = it->second;
                    m_tempSlots.erase(it);
                    op.kind = e.tempSlot == e.slot && !clobbered ? NodeOpKind::WriteNode : NodeOpKind::MoveNode;
                    op.fromSlot = e.tempSlot;
                    op.freeFrom = !clobbered && e.tempSlot != e.slot;
                    ops.push_back(op);
                    // Review S3: the owner may put this drop on the slot another of our pending drops
                    // holds; that one's answer must not free it then.
                    MarkWritten(e.room, e.slot);
                    break;
                }
                // The owner's own drop may land on a slot our pending request still holds.
                MarkWritten(e.room, e.slot);
                op.kind = NodeOpKind::WriteNode;
                ops.push_back(op);
                break;
            case NodeEventKind::DropRequest:
                op.kind = NodeOpKind::AllocateForPeer;
                op.fromSlot = e.slot;
                ops.push_back(op);
                break;
            case NodeEventKind::Update:
                MarkWritten(e.room, e.slot);
                op.kind = NodeOpKind::WriteNode;
                ops.push_back(op);
                break;
            case NodeEventKind::Free:
                op.kind = NodeOpKind::FreeNode;
                ops.push_back(op);
                break;
            }
            return ops;
        }

        size_t PendingDrops() const { return m_tempSlots.size(); }

    private:
        static uint32_t Key(uint16_t room, uint16_t slot) { return (static_cast<uint32_t>(room) << 16) | slot; }

        // An authoritative write to (room, slot): if one of our pending drops still holds that slot,
        // it now holds the owner's node, so that drop's answer moves its own node but frees nothing.
        void MarkWritten(uint16_t room, uint16_t slot)
        {
            auto it = m_tempSlots.find(Key(room, slot));
            if (it != m_tempSlots.end())
                it->second = true;
        }

        Player m_self;
        RoomOwnership m_owners;
        uint16_t m_lastSentRoom = kNoRoom;
        uint32_t m_roomSeq = 0;
        std::map<uint32_t, bool> m_tempSlots; // our DropRequests: (room, local slot) -> clobbered by an owner drop
    };
}
