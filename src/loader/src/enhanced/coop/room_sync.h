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
//    The owner accepts it if the item is still there; if the owner took it first, it answers
//    PickupRejected and the claimer's glue takes the item back out of the bag (UndoPickup). A claim the
//    owner can't place (the item not there, not known as taken) is never refused: a refusal must leave
//    the item in a bag. A pickup of our own drop still waiting for the owner's slot is sent with that slot.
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
    inline constexpr size_t kNodeRecordId = 0x10;      // record +0x08: the item id of a floor item
    inline constexpr int32_t kItemRecordType = 0x71;   // a floor item (0x78: a script item)
    inline constexpr int32_t kFixedRecordType = 0x70;  // a fixed object (locfix)
    inline constexpr size_t kNodeFixedStored = 0x48;   // fixed objects: 0x100 once the room was stored (record +0x40)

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

        // The players' own nodes (the live units' arrange slots; -1 = none). Each PC's game moves them
        // with its own players (and FixPlayerNodes before a capture), and they sit in a different room's
        // list on each PC (a bot warp or the loader's puppet moves don't move them), so a room as one PC
        // sends it (Snapshot, and its hash) leaves them out, and ApplyRoom leaves this PC's alone. Before,
        // a hand-off snapshot of tr00 from the guest, whose list lacked Billy's node 46, freed the host's
        // (room -1): the next capture had no Billy, and the rejoined guest played Rebecca with no partner.
        void SetPlayerSlots(int32_t a, int32_t b)
        {
            m_player[0] = a;
            m_player[1] = b;
        }
        bool IsPlayerSlot(uint16_t slot) const { return slot == m_player[0] || slot == m_player[1]; }
        // The arrange list a room's nodes are in: a room variant's are in its base room's (tr1f = 31 keeps them in
        // tr07's list 7). Node events name the room a player stands in, which can be the variant (the glue maps it
        // through the loaded scene); unset, a room is its own list.
        void SetListRoom(std::function<uint16_t(uint16_t)> listRoom) { m_listRoom = std::move(listRoom); }
        uint16_t ListRoom(uint16_t room) const { return m_listRoom ? m_listRoom(room) : room; }
        bool InRoom(uint16_t slot, uint16_t room) const
        {
            int32_t r = NodeRoom(slot);
            return r == room || r == ListRoom(room);
        }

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
                if (IsPlayerSlot(s))
                    continue; // each PC's own (SetPlayerSlots)
                RoomNodeEntry e;
                e.slot = s;
                std::memcpy(e.node.bytes.data(), NodePtr(s), kNodeSize);
                StoreI32(e.node.bytes.data() + kNodeNext, -1); // links are rebuilt by the receiver
                r.nodes.push_back(e);
            }
            return r;
        }

        uint64_t HashOf(uint16_t room) const { return HashRoom(Snapshot(room)); }

        // Open items day (16 Dec 2026): the rooms with a fixed object (a slot from FirstDynamicSlot, record type 0x70)
        // whose word at node +0x48 is set (0x100 once the game has stored that room; tr08's 1004-1006, pl18's
        // 1087-1091). A save record doesn't carry fixed objects, so a guest whose process never stored the room has 0
        // there: one room resync after each such join. The join sends these rooms with the record instead.
        std::vector<uint16_t> RoomsWithStoredFixed() const
        {
            std::vector<uint16_t> out;
            if (!Valid())
                return out;
            for (uint16_t room = 0; room < kRoomCount; room++)
                for (auto s : Slots(room))
                    if (s >= m_firstDynamic && LoadI32(NodePtr(s) + kNodeRecordType) == kFixedRecordType &&
                        LoadI32(NodePtr(s) + kNodeFixedStored) != 0)
                    {
                        out.push_back(room);
                        break;
                    }
            return out;
        }

        // Hashes of the non-empty rooms, except `skipA`/`skipB` (the players' rooms).
        std::vector<RoomHash> RoomHashes(uint16_t skipA, uint16_t skipB) const
        {
            std::vector<RoomHash> out;
            for (uint16_t room = 0; room < kRoomCount; room++)
                if (room != skipA && room != skipB && Head(room) >= 0)
                    out.push_back(RoomHash{room, HashOf(room)});
            return out;
        }

        // Makes the room's list exactly `r`: frees nodes not in it, takes/relinks the others. The
        // players' own nodes (SetPlayerSlots) stay as they are, wherever they are.
        void ApplyRoom(const RoomNodes& r, const FreeList& free)
        {
            for (auto s : Slots(r.room))
            {
                bool keep = IsPlayerSlot(s) ||
                            std::any_of(r.nodes.begin(), r.nodes.end(), [&](const RoomNodeEntry& e) { return e.slot == s; });
                if (!keep)
                    FreeNode(r.room, s, free);
            }
            for (const auto& e : r.nodes)
                if (!IsPlayerSlot(e.slot))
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
        // free node (unless `free` is given: it is taken off the free list and linked, for a player's
        // node that something freed), a room out of range or a node already in `room`.
        bool MoveToRoom(uint16_t slot, uint16_t room, const FreeList* free = nullptr)
        {
            if (slot >= kArrangeNodes || room >= kRoomCount)
                return false;
            int32_t current = NodeRoom(slot);
            if (current < 0 && free != nullptr)
            {
                if (free->take)
                    free->take(slot);
                StoreI32(NodePtr(slot) + kNodeRoom, room);
                Link(room, slot);
                return true;
            }
            if (current < 0 || current >= kRoomCount || current == room)
                return false;
            Unlink(static_cast<uint16_t>(current), slot);
            StoreI32(NodePtr(slot) + kNodeRoom, room);
            Link(room, slot);
            return true;
        }

        // The pickup at (room, slot) is still there; with `item` > 0, a floor item (record type 0x71) there must be
        // that item (record id, node +0x10): a slot both PCs use for different items isn't the one claimed.
        bool HasItem(uint16_t room, uint16_t slot, int32_t item = 0) const
        {
            if (!InRoom(slot, room))
                return false;
            int32_t type = LoadI32(NodePtr(slot) + kNodeRecordType);
            if (type == 0)
                return false;
            return item <= 0 || type != kItemRecordType || LoadI32(NodePtr(slot) + kNodeRecordId) == item;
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
        int32_t m_player[2] = {-1, -1};
        std::function<uint16_t(uint16_t)> m_listRoom;
    };

    // ---- The players in a save record ---------------------------------------------------------
    //
    // A cSaveManager slot record (0x1C850 bytes) holds sArrange from +0x154 (serialiser 0x4115D0):
    // node i (i < 1000) at +i * 0x5C (next, room, then the 0x54-byte record), the room heads at +0x1C360, and the players' last rooms
    // from 0x4124A0 at +0x1C624: i32 controlled room, partner room (scene +8, the base room), then
    // their node slots. A record's room init (0x60EC90) spawns the lists of those two rooms, builds
    // the controlled one's room as the current one, and picks the controlled character by its
    // node's type (0x60F0C5: type 5 Billy -> playerChange(2)).

    inline constexpr size_t kRecordArrange = 0x154;
    inline constexpr size_t kRecordArrangeNodes = 0x00;
    inline constexpr size_t kRecordPlayerRooms = 0x1C624; // from kRecordArrange
    inline constexpr uint16_t kRecordNodes = 1000;
    inline constexpr size_t kRecordNodePos = 0x08 + 0x20; // node + record +0x20: f32 pos[3], room-relative
    inline constexpr size_t kRecordNodeYaw = 0x08 + 0x30; // node + record +0x2C rot[3]: rot[1]

    struct RecordPlayers
    {
        int32_t controlledRoom = -1, partnerRoom = -1, controlledSlot = -1, partnerSlot = -1;
    };

    inline bool ReadRecordPlayers(const uint8_t* record, size_t size, RecordPlayers& out)
    {
        if (size < kRecordArrange + kRecordPlayerRooms + 16)
            return false;
        const uint8_t* p = record + kRecordArrange + kRecordPlayerRooms;
        out.controlledRoom = LoadI32(p);
        out.partnerRoom = LoadI32(p + 4);
        out.controlledSlot = LoadI32(p + 8);
        out.partnerSlot = LoadI32(p + 12);
        return true;
    }

    inline void WriteRecordPlayers(uint8_t* record, const RecordPlayers& r)
    {
        uint8_t* p = record + kRecordArrange + kRecordPlayerRooms;
        StoreI32(p, r.controlledRoom);
        StoreI32(p + 4, r.partnerRoom);
        StoreI32(p + 8, r.controlledSlot);
        StoreI32(p + 12, r.partnerSlot);
    }

    // The partner's node and room in a record: the room (base room) it is really in, at `pos`
    // (relative to that room's origin) facing `yaw`. Its node must already be in that room's list
    // (the capture serialises the lists). False if the record has no partner node below 1000.
    inline bool PlaceRecordPartner(uint8_t* record, size_t size, int32_t listRoom, const float pos[3], float yaw)
    {
        RecordPlayers r;
        if (!ReadRecordPlayers(record, size, r) || r.partnerSlot < 0 || r.partnerSlot >= kRecordNodes || listRoom < 0)
            return false;
        uint8_t* node = record + kRecordArrange + kRecordArrangeNodes + static_cast<size_t>(r.partnerSlot) * kNodeSize;
        for (int i = 0; i < 3; i++)
        {
            uint32_t bits;
            std::memcpy(&bits, &pos[i], 4);
            StoreI32(node + kRecordNodePos + i * 4, static_cast<int32_t>(bits));
        }
        uint32_t yawBits;
        std::memcpy(&yawBits, &yaw, 4);
        StoreI32(node + kRecordNodeYaw, static_cast<int32_t>(yawBits));
        r.partnerRoom = listRoom;
        WriteRecordPlayers(record, r);
        return true;
    }

    // A record for the other player when the two characters are in different rooms: their places
    // swap, so that player's load builds its own character's room and controls it (as a save made
    // while controlling that character). False (unchanged) when they share a room or one is unknown.
    inline bool SwapRecordPlayers(uint8_t* record, size_t size)
    {
        RecordPlayers r;
        if (!ReadRecordPlayers(record, size, r) || r.controlledRoom < 0 || r.partnerRoom < 0 || r.controlledRoom == r.partnerRoom ||
            r.controlledSlot < 0 || r.partnerSlot < 0)
            return false;
        WriteRecordPlayers(record, RecordPlayers{r.partnerRoom, r.controlledRoom, r.partnerSlot, r.controlledSlot});
        return true;
    }

    // The type of a record node (node + record +4; 0x60F0C5 reads it through getNode 0x40FD70): 5 and up is
    // Billy (playerChange(2)), below is Rebecca.
    inline constexpr size_t kRecordNodeType = 0x08 + 0x04;

    // The character of a record's controlled node: 1 Rebecca, 2 Billy, 0 unknown.
    inline int RecordControlledCharacter(const uint8_t* record, size_t size)
    {
        RecordPlayers r;
        if (!ReadRecordPlayers(record, size, r) || r.controlledSlot < 0 || r.controlledSlot >= kRecordNodes)
            return 0;
        const uint8_t* node = record + kRecordArrange + kRecordArrangeNodes + static_cast<size_t>(r.controlledSlot) * kNodeSize;
        return static_cast<uint32_t>(LoadI32(node + kRecordNodeType)) >= 5 ? 2 : 1;
    }

    // A save record the guest loads along with the host (Load Game in step): with the characters in
    // different rooms it must build the guest's character's room and control it, like a capture sent to
    // the guest (SwapRecordPlayers). A save holds the saving player's character as the controlled one,
    // usually the host's; one made while controlling the guest's character (single-player zapping) loads
    // the guest's room already and stays as it is. False = unchanged.
    inline bool SwapRecordPlayersFor(uint8_t* record, size_t size, bool guestIsBilly)
    {
        int controlled = RecordControlledCharacter(record, size);
        if (controlled == 0 || controlled == (guestIsBilly ? 2 : 1))
            return false;
        return SwapRecordPlayers(record, size);
    }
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
        // Nothing to do (the glue logs them):
        PickupSent,      // our pickup of our own fresh drop at `fromSlot` waited for the owner's answer: sent for `slot`
        ClaimKept,       // owner: a claim for an item not on our floor and not known as taken: not refused (the claimer keeps it)
        ClaimRepeated,   // owner: a claim for an item the claimer already got: nothing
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

    // Both players opened the "take it?" screen on one item. The other player's pickup took it off this PC's floor
    // while this PC's screen was still open, and the screen's later confirm put it into this player's bag as well,
    // with no pickup event (the unit was gone): one item in both bags (13 of 20 soak rounds). Armed by such a remote
    // pickup with this player's own count of the item; Check says how many to take back out when that count grows
    // within kWindowMs by more than this player's own pickups of the item.
    //
    // The bag gains an item at the screen's confirm and the game's pickup (0x4DE730, the local pickup event) comes
    // ~1.5 s later, in the screen's message phase (5; normal play, phase 1, follows ~1 s after it; in game, 15 Dec
    // 2026). So a rise is judged only once the game is back in normal play and kSettleMs after the rise: a local pickup of the item before then (another unit of it, such as this player's own fresh
    // drop taken next) was a real one and isn't taken back. Before, the first rise was taken back at once and a local
    // pickup only disarmed the guard if it came first: a real pickup within the window went back out of the bag while
    // its pickup event still reached the owner, and the item was in neither bag.
    class PickupGuard
    {
    public:
        static constexpr uint64_t kWindowMs = 8000;
        static constexpr uint64_t kSettleMs = 500;

        void Arm(int32_t item, int32_t amount, int32_t ownCount, uint64_t nowMs)
        {
            m_armed = true;
            m_item = item;
            m_amount = amount > 0 ? amount : 1;
            m_base = ownCount;
            m_local = 0;
            m_riseMs = 0;
            m_until = nowMs + kWindowMs;
        }
        // A pickup of the item through the game's own pickup (another unit of it): not the screen's late confirm.
        void OnLocalPickup(int32_t item, int32_t amount = 1)
        {
            if (m_armed && item == m_item)
                m_local += amount > 0 ? amount : 1;
        }

        // A confirmed transfer can change the count of this item while the take prompt is open.
        void OnBagTransfer(int32_t delta) { m_base = std::max(0, m_base + delta); }
        // `playing`: the game is in normal play (no item screen or message open).
        int32_t Check(int32_t ownCount, bool playing, uint64_t nowMs)
        {
            if (!m_armed)
                return 0;
            if (ownCount < m_base)
                m_base = ownCount; // used or dropped meanwhile
            int32_t extra = ownCount - m_base - m_local;
            if (extra <= 0)
            {
                m_riseMs = 0;
                if (nowMs > m_until)
                    m_armed = false;
                return 0;
            }
            if (m_riseMs == 0)
            {
                if (nowMs > m_until)
                {
                    m_armed = false; // a rise after the window: not the screen's confirm
                    return 0;
                }
                m_riseMs = nowMs;
            }
            if (!playing || nowMs < m_riseMs + kSettleMs)
                return 0;
            m_armed = false;
            return std::min(extra, m_amount);
        }
        bool Armed() const { return m_armed; }
        int32_t Item() const { return m_item; }

    private:
        bool m_armed = false;
        int32_t m_item = 0, m_amount = 0, m_base = 0, m_local = 0;
        uint64_t m_until = 0, m_riseMs = 0;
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

        // Returns false when the pickup waits: the item is our own drop whose DropRequest the owner hasn't answered
        // yet. Its slot is only ours (the owner may have put it at another slot, or have another item there); the
        // answer sends the pickup for the real slot. Claimed by the temp slot, the owner refused it (nothing there) or
        // took another item off its floor, and our bag gave the item back: it was in neither bag.
        bool OnLocalPickup(uint16_t room, uint16_t slot, int32_t item, int32_t amount, Outbox& out)
        {
            NoteTaken(room, slot, item, m_self);
            if (auto it = m_tempSlots.find(Key(room, slot)); it != m_tempSlots.end())
            {
                it->second.picked = true;
                it->second.item = item;
                it->second.amount = amount;
                return false;
            }
            SendPickup(room, slot, item, amount, out);
            return true;
        }

        void SendPickup(uint16_t room, uint16_t slot, int32_t item, int32_t amount, Outbox& out) const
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
                m_tempSlots[Key(room, slot)] = Pending{};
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
                if (Owns(e.room) && view.Valid() && !view.HasItem(e.room, e.slot, e.item))
                {
                    // A refusal takes the item out of the claimer's bag: only when it is in ours (we took it first).
                    // A claim we can't place (not on our floor there, not known as taken) is left to the claimer, and
                    // a claim for an item the claimer already got (the same pickup again) changes nothing.
                    const Taken* t = FindTaken(view, e.room, e.slot, e.item);
                    if (t != nullptr && t->by == m_self)
                    {
                        NodeEvent no = e;
                        no.kind = NodeEventKind::PickupRejected;
                        Post(out, SyncMessage::NodeEvent, no);
                        break;
                    }
                    op.kind = t != nullptr ? NodeOpKind::ClaimRepeated : NodeOpKind::ClaimKept;
                    ops.push_back(op);
                    break;
                }
                NoteTaken(e.room, e.slot, e.item, Other(m_self));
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
                    Pending pending = it->second;
                    bool clobbered = pending.clobbered;
                    m_tempSlots.erase(it);
                    if (pending.picked)
                    {
                        // We took our drop before this answer: our game already freed its temp node, so nothing is
                        // written here; the pickup goes to the owner for the slot it put the item at.
                        SendPickup(e.room, e.slot, pending.item, pending.amount, out);
                        op.kind = NodeOpKind::PickupSent;
                        op.fromSlot = e.tempSlot;
                        op.item = pending.item;
                        op.amount = pending.amount;
                        ops.push_back(op);
                        break;
                    }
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
                it->second.clobbered = true;
        }

        // The last pickups seen (ours and the other player's), newest last: who has an item that is gone from a slot.
        struct Taken
        {
            uint16_t room = 0, slot = 0;
            int32_t item = 0;
            Player by = Player::Host;
        };
        static constexpr size_t kTakenKept = 32;
        void NoteTaken(uint16_t room, uint16_t slot, int32_t item, Player by)
        {
            if (m_taken.size() >= kTakenKept)
                m_taken.erase(m_taken.begin());
            m_taken.push_back(Taken{room, slot, item, by});
        }
        // The newest pickup of `item` at `slot` in `room` (or its list room: a variant and its base room).
        const Taken* FindTaken(const ArrangeView& view, uint16_t room, uint16_t slot, int32_t item) const
        {
            for (auto it = m_taken.rbegin(); it != m_taken.rend(); ++it)
                if (it->slot == slot && (it->item == item || item <= 0) &&
                    (it->room == room || view.ListRoom(it->room) == view.ListRoom(room)))
                    return &*it;
            return nullptr;
        }

        struct Pending
        {
            bool clobbered = false; // an owner's node was written to the slot
            bool picked = false;    // we took the item before the answer (OnLocalPickup)
            int32_t item = 0, amount = 0;
        };

        Player m_self;
        RoomOwnership m_owners;
        uint16_t m_lastSentRoom = kNoRoom;
        uint32_t m_roomSeq = 0;
        std::map<uint32_t, Pending> m_tempSlots; // our DropRequests: (room, local slot)
        std::vector<Taken> m_taken;
    };
}
