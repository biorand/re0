#pragma once

// Co-op shared world state sync: wire format (issue #139, milestone M2). No Windows dependency and
// no game memory access: everything works on byte buffers, so the tests run on Linux too.
//
// All sync messages go over the reliable ordered channel, ids 0x180..0x1BF (game messages start at
// net::kFirstGameMessage; 0x100..0x17F belong to coop/game_format.h). Integers are little-endian and
// written field by field with net::Writer/Reader; the offsets below are wire offsets. The wiki page
// Co-op-Network ("State sync (design)") documents the same layout.
//
// Game constants (Jan 28 2025 build):
//   sFlagManager bitset   *0xDCC014 + 0x20, 0x11C bytes, flag n = bit (n & 31) of dword (n >> 5)
//   Bag            sItem + 0x20 (Rebecca) / + 0x60 (Billy), 0x40 bytes; per-character byte at
//                  sItem + 0xA0 / + 0xA1 (carried as a 17th word, see BagData)
//   sArrange node  0x5C bytes at sArrange + 0x28 + slot * 0x5C; room heads at sArrange + 0x24CE8
//   Save record    0x1C850 bytes

#include "net_format.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace enhanced::coop::sync
{
    using net::Reader;
    using net::Writer;

    // ---- Game sizes -----------------------------------------------------------------------------

    inline constexpr size_t kFlagBytes = 0x11C;
    inline constexpr uint16_t kFlagCount = static_cast<uint16_t>(kFlagBytes * 8); // 2272, ids 0..0x8DF
    inline constexpr size_t kBagBytes = 0x40;
    inline constexpr size_t kBagWords = 17;                  // 16 bag words + the per-character byte
    inline constexpr size_t kBagDataBytes = kBagWords * 4;  // 0x44
    inline constexpr size_t kNodeSize = 0x5C;
    inline constexpr size_t kSaveRecordSize = 0x1C850;
    inline constexpr uint16_t kRoomCount = 175;
    inline constexpr uint16_t kNoRoom = 0xFFFF;

    inline bool GetBit(const uint8_t* bits, uint16_t id) { return (bits[id >> 3] >> (id & 7)) & 1; }
    inline void SetBit(uint8_t* bits, uint16_t id, bool value)
    {
        uint8_t mask = static_cast<uint8_t>(1u << (id & 7));
        bits[id >> 3] = value ? static_cast<uint8_t>(bits[id >> 3] | mask) : static_cast<uint8_t>(bits[id >> 3] & ~mask);
    }

    // Bag ranges (review finding 3; wiki Item IDs): item ids 0..179 plus 180, the second-slot filler;
    // an equipped index -1 (none) or 0..5; counts not negative except -1, at most 0xFFFF.
    inline constexpr int32_t kMaxItemId = 180;
    inline bool ValidItemId(int32_t id) { return id >= 0 && id <= kMaxItemId; }
    inline bool ValidBagWord(size_t word, uint32_t value)
    {
        auto v = static_cast<int32_t>(value);
        if (word == 0)
            return true; // unknown00
        if (word >= 1 && word <= 14)
            return (word % 2 == 1) ? ValidItemId(v) : (v >= -1 && v <= 0xFFFF); // items[6] and the personal item: id, count
        if (word == 15)
            return v >= -1 && v < 6; // equipped index
        if (word == 16)
            return value <= 0xFF; // the per-character byte, zero-extended
        return false;
    }

    // A bag as synced: the 0x40-byte Bag struct (charId, 6 slots, personal slot, equipped) as words
    // 0..15, and word 16 = the per-character byte (sItem + 0xA0 + character) zero-extended.
    struct BagData
    {
        std::array<uint8_t, kBagDataBytes> bytes{};

        uint32_t Word(size_t i) const
        {
            uint32_t v = 0;
            std::memcpy(&v, bytes.data() + i * 4, 4); // the game and the wire are both little-endian
            return v;
        }
        void SetWord(size_t i, uint32_t v) { std::memcpy(bytes.data() + i * 4, &v, 4); }
        bool operator==(const BagData&) const = default;

        static BagData From(const uint8_t* bag0x40, uint8_t characterByte)
        {
            BagData d;
            std::memcpy(d.bytes.data(), bag0x40, kBagBytes);
            d.SetWord(16, characterByte);
            return d;
        }

        bool Valid() const
        {
            for (size_t i = 0; i < kBagWords; i++)
                if (!ValidBagWord(i, Word(i)))
                    return false;
            return true;
        }
    };

    // A save record from the other PC (review finding 3): its sItem block (record +0x1C78C, the two bags
    // without their first word, 0x3C bytes each, then the two per-character bytes) holds valid bags, the
    // same ranges as BagState. The rest is the game's own format, loaded as a save from disk is.
    inline constexpr size_t kSaveItemBlock = 0x1C78C;
    inline bool SaveRecordValid(const uint8_t* record, size_t size)
    {
        if (size != kSaveRecordSize)
            return false;
        for (size_t c = 0; c < 2; c++)
            for (size_t w = 1; w < 16; w++)
            {
                uint32_t v = 0;
                std::memcpy(&v, record + kSaveItemBlock + c * 0x3C + (w - 1) * 4, 4);
                if (!ValidBagWord(w, v))
                    return false;
            }
        return true;
    }

    struct Node
    {
        std::array<uint8_t, kNodeSize> bytes{};
        bool operator==(const Node&) const = default;

        uint32_t Word(size_t at) const
        {
            return static_cast<uint32_t>(bytes[at]) | (static_cast<uint32_t>(bytes[at + 1]) << 8) |
                   (static_cast<uint32_t>(bytes[at + 2]) << 16) | (static_cast<uint32_t>(bytes[at + 3]) << 24);
        }
        // Review finding 3: a node from the other PC holds a record type sArrange can hold, so
        // sArrange::loadCharRaw (0x410BB0) never creates a unit of a class that doesn't exist: 0 (a removed
        // pickup), 0x02 / 0x05 (Rebecca's / Billy's spawn), 0x10..0x6F (enemies), 0x70 (fixed objects),
        // 0x71 (items) and 0x78 (script items). Items carry an item id (record +0x08, node +0x10).
        bool Valid() const
        {
            uint32_t type = Word(0x0C);
            if (type == 0x71 || type == 0x78)
                return ValidItemId(static_cast<int32_t>(Word(0x10)));
            return type == 0 || type == 0x02 || type == 0x05 || (type >= 0x10 && type <= 0x70);
        }
    };

    // ---- Message ids ----------------------------------------------------------------------------

    enum class SyncMessage : uint16_t
    {
        FlagDelta = 0x180,
        FlagFull = 0x181,
        BagState = 0x182,
        BagProposal = 0x183,
        RoomNodes = 0x184,
        NodeEvent = 0x185,
        PlayerRoom = 0x186,
        StateHashes = 0x187,
        ResyncRequest = 0x188,
        ResyncBlock = 0x189,
        NewGame = 0x18A,     // host -> guest: the host started a new game from its title screen (M14)
        NewGameAck = 0x18B,  // guest -> host: the guest started the same new game (or can't)
        OpeningSkip = 0x18C, // either way: a skip vote in the new game's opening, or the host's "skip now"
        JoinHold = 0x18D,    // host -> guest: the host froze its game for the guest's join; its save record follows (#176)
        JoinReady = 0x18E,   // guest -> host: that record is loaded and this game is frozen in its first room
        JoinResume = 0x18F,  // host -> guest: resume now (the host resumes after delayMs)
        LoadGame = 0x190,    // host -> guest: the host loads a saved game; its record follows at the start caption (M19)
        LoadGameAck = 0x191, // guest -> host: the guest loads it too (or can't)
        CaptionReady = 0x192, // guest -> host: held at the start caption of a followed start (caption_sync.h)
        CaptionGo = 0x193,    // host -> guest: open it now (the host opens it delayMs later)
        CaptionVote = 0x194,  // either way: a skip vote while the caption shows
        CaptionSkip = 0x195,  // host -> guest: both voted: close it now
        // 0x196..0x198: hold to swap characters (swap.h SwapMessage: Go, Ready, Commit; 16 Dec 2026).
        TeamStats = 0x199,    // either way: this player's kills, shots and recoveries since the last one; host -> guest: its saves and time (team_stats.h)
        BoxItems = 0x19A,     // either way: what the loader's item box lost and gained; host -> guest: the whole box (box_sync.h)
        DeathReload = 0x19B, // host -> guest: after a shared game over the host reloads its last save (1), or not (0) (pause_death.h)
        Restart = 0x19C,     // either way: a new SyncSession on the sender starts its counts here (reply 0: answer with one; 1: the answer)
        // 0x19D..0x1BF reserved for state sync.
    };
    inline constexpr uint16_t kFirstSyncMessage = 0x180;
    inline constexpr uint16_t kLastSyncMessage = 0x1BF;
    inline constexpr bool IsSyncMessage(uint16_t type) { return type >= kFirstSyncMessage && type <= kLastSyncMessage; }

    // Players by network role (host = 0, guest = 1), characters by net::Character (Rebecca 0, Billy 1).
    enum class Player : uint8_t
    {
        Host = 0,
        Guest = 1,
    };
    inline Player Other(Player p) { return p == Player::Host ? Player::Guest : Player::Host; }

    // A message ready to send: on the reliable channel, or with `unreliable` on the unreliable
    // sequenced one (a periodic state whose next copy replaces it: the timer's refresh).
    struct OutMessage
    {
        uint16_t type = 0;
        std::vector<uint8_t> payload;
        bool unreliable = false;
    };
    using Outbox = std::vector<OutMessage>;

    // ---- FlagDelta (0x180) ----------------------------------------------------------------------
    //   0x00 u32 seq     sender's flag sequence: +1 per FlagDelta with changes (an ack-only delta
    //                    repeats the last one)
    //   0x04 u32 ack     newest peer flag seq the sender has applied (the host's ack lets the guest
    //                    drop its pending changes)
    //   0x08 u16 count
    //   0x0A u16 reserved
    //   0x0C count x { u16 id; u8 value (0/1); u8 reserved }
    struct FlagChange
    {
        uint16_t id = 0;
        uint8_t value = 0;
        bool operator==(const FlagChange&) const = default;
    };
    struct FlagDelta
    {
        uint32_t seq = 0;
        uint32_t ack = 0;
        std::vector<FlagChange> changes;
    };

    inline size_t EncodedSize(const FlagDelta& m) { return 0x0C + m.changes.size() * 4; }
    inline void Write(Writer& w, const FlagDelta& m)
    {
        w.U32(m.seq);
        w.U32(m.ack);
        w.U16(static_cast<uint16_t>(m.changes.size()));
        w.U16(0);
        for (const auto& c : m.changes)
        {
            w.U16(c.id);
            w.U8(c.value);
            w.U8(0);
        }
    }
    inline bool Read(Reader& r, FlagDelta& m)
    {
        m.seq = r.U32();
        m.ack = r.U32();
        uint16_t count = r.U16();
        r.U16();
        if (!r.Ok() || count > kFlagCount || r.Remaining() < count * 4u)
            return false;
        m.changes.resize(count);
        for (auto& c : m.changes)
        {
            c.id = r.U16();
            c.value = r.U8();
            r.U8();
            if (c.id >= kFlagCount || c.value > 1)
                return false;
        }
        return r.Ok();
    }

    // ---- FlagFull (0x181) -----------------------------------------------------------------------
    //   0x00 u32 seq     the host's flag seq this bitset includes
    //   0x04 u32 ack     newest guest flag seq included
    //   0x08 u64 hash    StateHash of the bitset (checked by the receiver)
    //   0x10 u8[0x11C]   bitset
    struct FlagFull
    {
        uint32_t seq = 0;
        uint32_t ack = 0;
        uint64_t hash = 0;
        std::array<uint8_t, kFlagBytes> bits{};
    };
    inline size_t EncodedSize(const FlagFull&) { return 0x10 + kFlagBytes; }
    inline void Write(Writer& w, const FlagFull& m)
    {
        w.U32(m.seq);
        w.U32(m.ack);
        w.U64(m.hash);
        w.Bytes(m.bits.data(), m.bits.size());
    }
    inline bool Read(Reader& r, FlagFull& m)
    {
        m.seq = r.U32();
        m.ack = r.U32();
        m.hash = r.U64();
        const uint8_t* p = r.Skip(kFlagBytes);
        if (p == nullptr)
            return false;
        std::memcpy(m.bits.data(), p, kFlagBytes);
        return r.Ok();
    }

    // ---- BagState (0x182) -----------------------------------------------------------------------
    // The owner's bag (the PC controlling that character), sent whole whenever it changes and as
    // the answer to every proposal.
    //   0x00 u8  character      net::Character
    //   0x01 u8  answer         BagAnswer for `proposal`
    //   0x02 u16 reserved
    //   0x04 u32 version        owner's bag version, +1 per change
    //   0x08 u32 proposal       id of the proposal this answers (0 = none)
    //   0x0C u8[0x44]           BagData
    enum class BagAnswer : uint8_t
    {
        None = 0,
        Accepted = 1,
        Rejected = 2,
    };
    struct BagState
    {
        uint8_t character = 0;
        BagAnswer answer = BagAnswer::None;
        uint32_t version = 0;
        uint32_t proposal = 0;
        BagData bag;
    };
    inline size_t EncodedSize(const BagState&) { return 0x0C + kBagDataBytes; }
    inline void Write(Writer& w, const BagState& m)
    {
        w.U8(m.character);
        w.U8(static_cast<uint8_t>(m.answer));
        w.U16(0);
        w.U32(m.version);
        w.U32(m.proposal);
        w.Bytes(m.bag.bytes.data(), kBagDataBytes);
    }
    inline bool Read(Reader& r, BagState& m)
    {
        m.character = r.U8();
        m.answer = static_cast<BagAnswer>(r.U8());
        r.U16();
        m.version = r.U32();
        m.proposal = r.U32();
        const uint8_t* p = r.Skip(kBagDataBytes);
        if (p == nullptr || m.character > 1 || static_cast<uint8_t>(m.answer) > 2)
            return false;
        std::memcpy(m.bag.bytes.data(), p, kBagDataBytes);
        return r.Ok() && m.bag.Valid();
    }

    // ---- BagProposal (0x183) --------------------------------------------------------------------
    // A change to the other player's bag. Transfers are replayed by the receiver on its own bag.
    // Other edits use word-level compare-and-set.
    //   0x00 u8  character
    //   0x01 u8  count          1..17
    //   0x02 u8  move count     0..28
    //   0x03 u8  reserved
    //   0x04 u32 id             proposer's proposal id, +1 each (never 0)
    //   0x08 u32 baseVersion    the owner's version the proposer had applied (diagnostics)
    //   0x0C count x { u8 word (0..16); u8[3] reserved; u32 old; u32 new }
    //   moves x { u8 slot (0..6); u8 flags (give/whole/two-slot); u16 id; i32 count;
    //             i32 stackTo; i32 fillerCount }
    struct WordChange
    {
        uint8_t word = 0;
        uint32_t oldValue = 0;
        uint32_t newValue = 0;
        bool operator==(const WordChange&) const = default;
    };
    struct BagMove
    {
        int32_t id = 0;
        int32_t count = 0;
        bool toPartner = true;
        uint8_t slot = 0;
        bool whole = true;
        int32_t stackTo = 0;
        bool twoSlot = false;
        int32_t fillerCount = 0;
        bool operator==(const BagMove&) const = default;
    };
    struct BagProposal
    {
        uint8_t character = 0;
        uint32_t id = 0;
        uint32_t baseVersion = 0;
        std::vector<WordChange> words;
        std::vector<BagMove> moves;
    };
    inline size_t EncodedSize(const BagProposal& m) { return 0x0C + m.words.size() * 12 + m.moves.size() * 16; }
    inline void Write(Writer& w, const BagProposal& m)
    {
        w.U8(m.character);
        w.U8(static_cast<uint8_t>(m.words.size()));
        w.U8(static_cast<uint8_t>(m.moves.size()));
        w.U8(0);
        w.U32(m.id);
        w.U32(m.baseVersion);
        for (const auto& c : m.words)
        {
            w.U8(c.word);
            w.U8(0);
            w.U16(0);
            w.U32(c.oldValue);
            w.U32(c.newValue);
        }
        for (const auto& move : m.moves)
        {
            w.U8(move.slot);
            w.U8(static_cast<uint8_t>((move.toPartner ? 1 : 0) | (move.whole ? 2 : 0) | (move.twoSlot ? 4 : 0)));
            w.U16(static_cast<uint16_t>(move.id));
            w.U32(static_cast<uint32_t>(move.count));
            w.U32(static_cast<uint32_t>(move.stackTo));
            w.U32(static_cast<uint32_t>(move.fillerCount));
        }
    }
    inline bool Read(Reader& r, BagProposal& m)
    {
        m.character = r.U8();
        uint8_t count = r.U8();
        uint8_t moves = r.U8();
        r.U8();
        m.id = r.U32();
        m.baseVersion = r.U32();
        if (!r.Ok() || m.character > 1 || m.id == 0 || count == 0 || count > kBagWords || moves > 28)
            return false;
        m.words.resize(count);
        for (auto& c : m.words)
        {
            c.word = r.U8();
            r.U8();
            r.U16();
            c.oldValue = r.U32();
            c.newValue = r.U32();
            if (c.word >= kBagWords || !ValidBagWord(c.word, c.oldValue) || !ValidBagWord(c.word, c.newValue))
                return false;
        }
        m.moves.resize(moves);
        for (auto& move : m.moves)
        {
            move.slot = r.U8();
            uint8_t flags = r.U8();
            move.toPartner = (flags & 1) != 0;
            move.whole = (flags & 2) != 0;
            move.twoSlot = (flags & 4) != 0;
            move.id = r.U16();
            move.count = static_cast<int32_t>(r.U32());
            move.stackTo = static_cast<int32_t>(r.U32());
            move.fillerCount = static_cast<int32_t>(r.U32());
            if (move.slot > 6 || flags > 7 || move.id == 0 || move.id == 180 || !ValidBagWord(1, move.id) ||
                !ValidBagWord(2, move.count) || !ValidBagWord(2, move.stackTo) || !ValidBagWord(2, move.fillerCount) ||
                (!move.whole && move.count == 0) || (move.twoSlot && (!move.toPartner || !move.whole || move.slot >= 5)))
                return false;
        }
        return r.Ok();
    }

    // ---- RoomNodes (0x184) ----------------------------------------------------------------------
    // A room's whole sArrange node list (its state). The receiver makes its list for that room
    // exactly this one (ArrangeView::ApplyRoom).
    //   0x00 u16 room
    //   0x02 u8  reason         RoomNodesReason
    //   0x03 u8  reserved
    //   0x04 u16 count
    //   0x06 u16 reserved
    //   0x08 count x { u16 slot; u16 reserved; u8[0x5C] node }   (sorted by slot)
    enum class RoomNodesReason : uint8_t
    {
        Handoff = 1, // the sender owned the room and stops owning it, or left it
        Resync = 2,  // hashes differed
        Request = 3, // answer to a ResyncRequest
    };
    struct RoomNodeEntry
    {
        uint16_t slot = 0;
        Node node;
        bool operator==(const RoomNodeEntry&) const = default;
    };
    struct RoomNodes
    {
        uint16_t room = 0;
        RoomNodesReason reason = RoomNodesReason::Handoff;
        std::vector<RoomNodeEntry> nodes;
    };
    inline constexpr size_t kMaxRoomNodes = 0x4E8; // every node of sArrange
    inline size_t EncodedSize(const RoomNodes& m) { return 0x08 + m.nodes.size() * (4 + kNodeSize); }
    inline void Write(Writer& w, const RoomNodes& m)
    {
        w.U16(m.room);
        w.U8(static_cast<uint8_t>(m.reason));
        w.U8(0);
        w.U16(static_cast<uint16_t>(m.nodes.size()));
        w.U16(0);
        for (const auto& e : m.nodes)
        {
            w.U16(e.slot);
            w.U16(0);
            w.Bytes(e.node.bytes.data(), kNodeSize);
        }
    }
    inline bool Read(Reader& r, RoomNodes& m)
    {
        m.room = r.U16();
        m.reason = static_cast<RoomNodesReason>(r.U8());
        r.U8();
        uint16_t count = r.U16();
        r.U16();
        if (!r.Ok() || m.room >= kRoomCount || count > kMaxRoomNodes || r.Remaining() < count * (4 + kNodeSize))
            return false;
        m.nodes.resize(count);
        for (auto& e : m.nodes)
        {
            e.slot = r.U16();
            r.U16();
            const uint8_t* p = r.Skip(kNodeSize);
            if (p == nullptr || e.slot >= kMaxRoomNodes)
                return false;
            std::memcpy(e.node.bytes.data(), p, kNodeSize);
            if (!e.node.Valid())
                return false;
        }
        return r.Ok();
    }

    // ---- NodeEvent (0x185) ----------------------------------------------------------------------
    //   0x00 u16 room
    //   0x02 u16 slot
    //   0x04 u8  kind           NodeEventKind
    //   0x05 u8  reserved
    //   0x06 u16 tempSlot       Drop answering a DropRequest: the requester's local slot (else 0xFFFF)
    //   0x08 i32 item           item id (pickup/drop; 0 otherwise)
    //   0x0C i32 amount
    //   0x10 u8[0x5C] node      Drop/DropRequest/Update: the node; zero otherwise
    enum class NodeEventKind : uint8_t
    {
        Pickup = 1,         // the item at (room, slot) was picked up (owner: fact; non-owner: claim)
        PickupRejected = 2, // owner -> claimer: someone else had it; take `item`/`amount` back out of the bag
        Drop = 3,           // owner -> peer: a node was allocated at `slot` with this content
        DropRequest = 4,    // non-owner -> owner: please allocate; `slot` is the requester's local slot
        Update = 5,         // owner -> peer: node content changed (partial pickup, script item taken)
        Free = 6,           // owner -> peer: the node was freed
    };
    inline constexpr uint16_t kNoSlot = 0xFFFF;
    struct NodeEvent
    {
        uint16_t room = 0;
        uint16_t slot = 0;
        NodeEventKind kind = NodeEventKind::Pickup;
        uint16_t tempSlot = kNoSlot;
        int32_t item = 0;
        int32_t amount = 0;
        Node node;
    };
    inline size_t EncodedSize(const NodeEvent&) { return 0x10 + kNodeSize; }
    inline void Write(Writer& w, const NodeEvent& m)
    {
        w.U16(m.room);
        w.U16(m.slot);
        w.U8(static_cast<uint8_t>(m.kind));
        w.U8(0);
        w.U16(m.tempSlot);
        w.U32(static_cast<uint32_t>(m.item));
        w.U32(static_cast<uint32_t>(m.amount));
        w.Bytes(m.node.bytes.data(), kNodeSize);
    }
    inline bool Read(Reader& r, NodeEvent& m)
    {
        m.room = r.U16();
        m.slot = r.U16();
        m.kind = static_cast<NodeEventKind>(r.U8());
        r.U8();
        m.tempSlot = r.U16();
        m.item = static_cast<int32_t>(r.U32());
        m.amount = static_cast<int32_t>(r.U32());
        const uint8_t* p = r.Skip(kNodeSize);
        if (p == nullptr || m.room >= kRoomCount || m.slot >= kMaxRoomNodes ||
            (m.tempSlot != kNoSlot && m.tempSlot >= kMaxRoomNodes))
            return false;
        auto k = static_cast<uint8_t>(m.kind);
        if (k < 1 || k > 6)
            return false;
        // A refused pickup takes `item` back out of the bag: it must be an item id.
        if (m.kind == NodeEventKind::PickupRejected && !ValidItemId(m.item))
            return false;
        std::memcpy(m.node.bytes.data(), p, kNodeSize);
        return r.Ok() && m.node.Valid();
    }

    // ---- PlayerRoom (0x186) ---------------------------------------------------------------------
    // The sender's player is now in `room` (kNoRoom while loading / on the title screen). Drives
    // RoomOwnership on both PCs, in order with the node events.
    //   0x00 u16 room
    //   0x02 u16 reserved
    //   0x04 u32 seq            +1 per room change of the sender
    struct PlayerRoom
    {
        uint16_t room = kNoRoom;
        uint32_t seq = 0;
    };
    inline size_t EncodedSize(const PlayerRoom&) { return 8; }
    inline void Write(Writer& w, const PlayerRoom& m)
    {
        w.U16(m.room);
        w.U16(0);
        w.U32(m.seq);
    }
    inline bool Read(Reader& r, PlayerRoom& m)
    {
        m.room = r.U16();
        r.U16();
        m.seq = r.U32();
        return r.Ok() && (m.room < kRoomCount || m.room == kNoRoom);
    }

    // ---- StateHashes (0x187) --------------------------------------------------------------------
    // Sent every ~2 s on the reliable channel, so it arrives after every sync message the sender
    // sent before it. Compared only when the sender had processed everything the receiver sent
    // (recvCount == receiver's sentCount): see state_hash.h.
    //   0x00 u32 sentCount      sync messages the sender sent before this one (StateHashes excluded)
    //   0x04 u32 recvCount      sync messages the sender had received and applied (StateHashes excluded)
    //   0x08 u64 flags          hash of the flag bitset
    //   0x10 u64 bag[2]         hash of each BagData (Rebecca, Billy)
    //   0x20 i32 hp[2]          life of Rebecca, Billy (unit +0x1030) as the sender sees it
    //   0x28 u16 roomCount
    //   0x2A u16 reserved
    //   0x2C roomCount x { u16 room; u16 reserved; u64 hash }  rooms neither player is in, sorted
    struct RoomHash
    {
        uint16_t room = 0;
        uint64_t hash = 0;
        bool operator==(const RoomHash&) const = default;
    };
    struct StateHashes
    {
        uint32_t sentCount = 0;
        uint32_t recvCount = 0;
        uint64_t flags = 0;
        uint64_t bag[2] = {};
        int32_t hp[2] = {};
        std::vector<RoomHash> rooms;
    };
    inline size_t EncodedSize(const StateHashes& m) { return 0x2C + m.rooms.size() * 12; }
    inline void Write(Writer& w, const StateHashes& m)
    {
        w.U32(m.sentCount);
        w.U32(m.recvCount);
        w.U64(m.flags);
        w.U64(m.bag[0]);
        w.U64(m.bag[1]);
        w.U32(static_cast<uint32_t>(m.hp[0]));
        w.U32(static_cast<uint32_t>(m.hp[1]));
        w.U16(static_cast<uint16_t>(m.rooms.size()));
        w.U16(0);
        for (const auto& h : m.rooms)
        {
            w.U16(h.room);
            w.U16(0);
            w.U64(h.hash);
        }
    }
    inline bool Read(Reader& r, StateHashes& m)
    {
        m.sentCount = r.U32();
        m.recvCount = r.U32();
        m.flags = r.U64();
        m.bag[0] = r.U64();
        m.bag[1] = r.U64();
        m.hp[0] = static_cast<int32_t>(r.U32());
        m.hp[1] = static_cast<int32_t>(r.U32());
        uint16_t count = r.U16();
        r.U16();
        if (!r.Ok() || count > kRoomCount || r.Remaining() < count * 12u)
            return false;
        m.rooms.resize(count);
        for (auto& h : m.rooms)
        {
            h.room = r.U16();
            r.U16();
            h.hash = r.U64();
            if (h.room >= kRoomCount)
                return false;
        }
        return r.Ok();
    }

    // ---- Resync blocks --------------------------------------------------------------------------

    enum class BlockKind : uint8_t
    {
        Flags = 1, // payload: FlagFull
        Bag = 2,   // index = character; payload: BagState
        Room = 3,  // room; payload: RoomNodes
        Hp = 4,    // index = character; payload: i32 life
        Save = 5,  // payload: a 0x1C850-byte save record (hard resync, applied by the game glue)
    };
    struct BlockId
    {
        BlockKind kind = BlockKind::Flags;
        uint8_t index = 0;
        uint16_t room = 0;
        bool operator==(const BlockId&) const = default;
    };

    // A block id as the detector makes them (state_hash.h): Flags and Save {0, 0}, Bag and Hp {character
    // 0/1, 0}, Room {0, room < kRoomCount}. Anything else from the network is refused by the decoders
    // (review S1: a room id reached ArrangeView's room table unchecked).
    inline bool ValidBlock(const BlockId& b)
    {
        switch (b.kind)
        {
        case BlockKind::Flags:
        case BlockKind::Save:
            return b.index == 0 && b.room == 0;
        case BlockKind::Bag:
        case BlockKind::Hp:
            return b.index < 2 && b.room == 0;
        case BlockKind::Room:
            return b.index == 0 && b.room < kRoomCount;
        }
        return false;
    }

    // ResyncRequest (0x188): "send me these blocks" (to the block's authority).
    //   0x00 u16 count
    //   0x02 u16 reserved
    //   0x04 count x { u8 kind; u8 index; u16 room }
    struct ResyncRequest
    {
        std::vector<BlockId> blocks;
    };
    inline size_t EncodedSize(const ResyncRequest& m) { return 4 + m.blocks.size() * 4; }
    inline void Write(Writer& w, const ResyncRequest& m)
    {
        w.U16(static_cast<uint16_t>(m.blocks.size()));
        w.U16(0);
        for (const auto& b : m.blocks)
        {
            w.U8(static_cast<uint8_t>(b.kind));
            w.U8(b.index);
            w.U16(b.room);
        }
    }
    inline bool Read(Reader& r, ResyncRequest& m)
    {
        uint16_t count = r.U16();
        r.U16();
        if (!r.Ok() || r.Remaining() < count * 4u)
            return false;
        m.blocks.resize(count);
        for (auto& b : m.blocks)
        {
            b.kind = static_cast<BlockKind>(r.U8());
            b.index = r.U8();
            b.room = r.U16();
            if (!ValidBlock(b))
                return false;
        }
        return r.Ok();
    }

    // ResyncBlock (0x189): one block of authoritative state; may be large (a save record).
    //   0x00 u8  kind
    //   0x01 u8  index
    //   0x02 u16 room
    //   0x04 u32 length
    //   0x08 u8[length] payload (see BlockKind)
    struct ResyncBlock
    {
        BlockId block;
        std::vector<uint8_t> payload;
    };
    inline size_t EncodedSize(const ResyncBlock& m) { return 8 + m.payload.size(); }
    inline void Write(Writer& w, const ResyncBlock& m)
    {
        w.U8(static_cast<uint8_t>(m.block.kind));
        w.U8(m.block.index);
        w.U16(m.block.room);
        w.U32(static_cast<uint32_t>(m.payload.size()));
        w.Bytes(m.payload.data(), m.payload.size());
    }
    inline bool Read(Reader& r, ResyncBlock& m)
    {
        m.block.kind = static_cast<BlockKind>(r.U8());
        m.block.index = r.U8();
        m.block.room = r.U16();
        uint32_t length = r.U32();
        if (!r.Ok() || !ValidBlock(m.block) || length != r.Remaining())
            return false;
        // A save record is exactly one record (the glue loads it into a save slot).
        if (m.block.kind == BlockKind::Save && length != kSaveRecordSize)
            return false;
        const uint8_t* p = r.Skip(length);
        if (p == nullptr && length != 0)
            return false;
        if (m.block.kind == BlockKind::Save && !SaveRecordValid(p, length))
            return false;
        m.payload.assign(p, p + length);
        return r.Ok();
    }

    // ---- Encode / decode ------------------------------------------------------------------------

    // ---- NewGame (0x18A), NewGameAck (0x18B), OpeningSkip (0x18C) -------------------------------------
    // M14: the guest follows the host's New Game from its own title screen, so both play the opening
    // together and the shared state starts from two fresh games (no save record, no reload).
    //   NewGame:     0x00 u32 serial (+1 per new game on the host)  0x04 u8 difficulty (sGameInfo +0x34)  0x05 u8[3] 0
    //   NewGameAck:  0x00 u32 serial  0x04 u8 following (1 = started it, 0 = can't: the host sends its save record)  0x05 u8[3] 0
    //   OpeningSkip: 0x00 u32 serial  0x04 u8 kind (0 = this player's vote, 1 = skip now: from the host)  0x05 u8 round  0x06 u8[2] 0
    struct NewGame
    {
        uint32_t serial = 0;
        uint8_t difficulty = 1;
    };
    struct NewGameAck
    {
        uint32_t serial = 0;
        uint8_t following = 0;
    };
    enum class OpeningSkipKind : uint8_t
    {
        Vote = 0,
        Skip = 1,
    };
    struct OpeningSkip
    {
        uint32_t serial = 0;
        OpeningSkipKind kind = OpeningSkipKind::Vote;
        uint8_t round = 0;
    };
    inline size_t EncodedSize(const NewGame&) { return 8; }
    inline size_t EncodedSize(const NewGameAck&) { return 8; }
    inline size_t EncodedSize(const OpeningSkip&) { return 8; }
    inline void Write(Writer& w, const NewGame& m)
    {
        w.U32(m.serial);
        w.U8(m.difficulty);
        w.U8(0);
        w.U16(0);
    }
    inline bool Read(Reader& r, NewGame& m)
    {
        m.serial = r.U32();
        m.difficulty = r.U8();
        r.U8();
        r.U16();
        return r.Ok() && m.difficulty <= 2;
    }
    inline void Write(Writer& w, const NewGameAck& m)
    {
        w.U32(m.serial);
        w.U8(m.following);
        w.U8(0);
        w.U16(0);
    }
    inline bool Read(Reader& r, NewGameAck& m)
    {
        m.serial = r.U32();
        m.following = r.U8();
        r.U8();
        r.U16();
        return r.Ok() && m.following <= 1;
    }
    inline void Write(Writer& w, const OpeningSkip& m)
    {
        w.U32(m.serial);
        w.U8(static_cast<uint8_t>(m.kind));
        w.U8(m.round);
        w.U16(0);
    }
    inline bool Read(Reader& r, OpeningSkip& m)
    {
        m.serial = r.U32();
        uint8_t kind = r.U8();
        m.kind = static_cast<OpeningSkipKind>(kind);
        m.round = r.U8();
        r.U16();
        return r.Ok() && kind <= 1;
    }

    // LoadGame (0x190) and LoadGameAck (0x191) are laid out as NewGame (difficulty 0) and NewGameAck; DeathReload (0x19B)
    // as NewGameAck (following: 1 the host reloads its last save, 0 that load failed).
    // CaptionReady, CaptionGo, CaptionVote and CaptionSkip (0x192..0x195) as JoinSignal (serial = the game start's;
    // delayMs: CaptionReady the guest's take-in time, CaptionGo the host's delay).

    // ---- JoinHold (0x18D), JoinReady (0x18E), JoinResume (0x18F) ---------------------------------------
    // #176: a join freezes both games. The host freezes and sends JoinHold before the save record; the
    // guest loads it, freezes in its first room and answers JoinReady; the host sends JoinResume and
    // resumes delayMs later (half the round trip), the guest as JoinResume arrives: the same moment.
    //   0x00 u32 serial (+1 per hold on the host)  0x04 u16 delayMs (JoinResume; 0 otherwise)  0x06 u16 flags
    //   flags (protocol 17): kJoinLive on JoinHold / JoinResume: the host doesn't freeze, it plays on while the
    //   guest loads (the guest still settles and sends JoinReady; JoinResume ends the join). Other bits 0.
    inline constexpr uint16_t kJoinLive = 1;
    struct JoinSignal
    {
        uint32_t serial = 0;
        uint16_t delayMs = 0;
        uint16_t flags = 0;
    };
    inline size_t EncodedSize(const JoinSignal&) { return 8; }
    inline void Write(Writer& w, const JoinSignal& m)
    {
        w.U32(m.serial);
        w.U16(m.delayMs);
        w.U16(m.flags);
    }
    inline bool Read(Reader& r, JoinSignal& m)
    {
        m.serial = r.U32();
        m.delayMs = r.U16();
        m.flags = r.U16();
        return r.Ok() && m.serial != 0 && m.delayMs <= 1000 && (m.flags & ~kJoinLive) == 0;
    }

    // ---- TeamStats (0x199) ----------------------------------------------------------------------------
    // The results' counts as the team's (team_stats.h, 16 Dec 2026). Kind 0 (Add): what this player's own play added
    // to its counts since the last one, the peer adds it to its own. Kind 1 (HostTotals, host -> guest): the host's
    // save count and play time, which the guest's results show.
    //   0x00 u8 kind  0x01 u8 kills  0x02 u8 shots  0x03 u8 recoveries  0x04 u32 saves  0x08 u32 play time (float bits)
    enum class TeamStatsKind : uint8_t
    {
        Add = 0,
        HostTotals = 1,
    };
    struct TeamStats
    {
        TeamStatsKind kind = TeamStatsKind::Add;
        uint8_t kills = 0, shots = 0, recoveries = 0;
        uint32_t saves = 0;
        uint32_t playTimeBits = 0; // sGameInfo's play time (GameState +0x04), a float, as its bits
        bool operator==(const TeamStats&) const = default;
    };
    inline size_t EncodedSize(const TeamStats&) { return 12; }
    inline void Write(Writer& w, const TeamStats& m)
    {
        w.U8(static_cast<uint8_t>(m.kind));
        w.U8(m.kills);
        w.U8(m.shots);
        w.U8(m.recoveries);
        w.U32(m.saves);
        w.U32(m.playTimeBits);
    }
    inline bool Read(Reader& r, TeamStats& m)
    {
        uint8_t kind = r.U8();
        m.kind = static_cast<TeamStatsKind>(kind);
        m.kills = r.U8();
        m.shots = r.U8();
        m.recoveries = r.U8();
        m.saves = r.U32();
        m.playTimeBits = r.U32();
        return r.Ok() && kind <= 1;
    }

    // ---- BoxItems (0x19A) -----------------------------------------------------------------------------
    // The loader's item box, one box for both players (box_sync.h, 16 Dec 2026). Kind 0 (Change): the items the
    // sender's box lost and gained while it was open (since the last one: while the box is open each change goes at
    // once). Kind 1 (Full, host -> guest): the host's whole box, in `added`. Kind 2 (Request, guest -> host): no
    // items; asks for a Full. Kinds 3..6 (protocol 21): the box is one player's at a time (box_sync.h BoxLock):
    // LockRequest and LockRelease (guest -> host), LockGrant and LockBusy (host -> guest), no items, `seq` the request.
    //   0x00 u8 kind  0x01 u8 reserved  0x02 u16 removed  0x04 u16 added  0x06 u16 seq (0 but for the lock kinds)
    //   0x08 (removed + added) x { i32 id; i32 count }   removed first; ids 1..179, counts 0..0xFFFF
    enum class BoxItemsKind : uint8_t
    {
        Change = 0,
        Full = 1,
        Request = 2,
        LockRequest = 3,
        LockRelease = 4,
        LockGrant = 5,
        LockBusy = 6,
    };
    inline constexpr bool IsLockKind(BoxItemsKind k) { return k >= BoxItemsKind::LockRequest && k <= BoxItemsKind::LockBusy; }
    struct BoxItem
    {
        int32_t id = 0;
        int32_t count = 0;
        bool operator==(const BoxItem&) const = default;
    };
    struct BoxItems
    {
        inline static constexpr size_t kMaxItems = 512;
        BoxItemsKind kind = BoxItemsKind::Change;
        std::vector<BoxItem> removed;
        std::vector<BoxItem> added;
        uint16_t seq = 0; // the lock kinds' request
        bool operator==(const BoxItems&) const = default;
    };
    inline size_t EncodedSize(const BoxItems& m) { return 8 + 8 * (m.removed.size() + m.added.size()); }
    inline void Write(Writer& w, const BoxItems& m)
    {
        w.U8(static_cast<uint8_t>(m.kind));
        w.U8(0);
        w.U16(static_cast<uint16_t>(m.removed.size()));
        w.U16(static_cast<uint16_t>(m.added.size()));
        w.U16(m.seq);
        for (const auto* list : {&m.removed, &m.added})
            for (const BoxItem& item : *list)
            {
                w.U32(static_cast<uint32_t>(item.id));
                w.U32(static_cast<uint32_t>(item.count));
            }
    }
    inline bool Read(Reader& r, BoxItems& m)
    {
        uint8_t kind = r.U8();
        r.U8();
        uint16_t removed = r.U16();
        uint16_t added = r.U16();
        m.seq = r.U16();
        if (!r.Ok() || kind > static_cast<uint8_t>(BoxItemsKind::LockBusy) || removed + added > BoxItems::kMaxItems ||
            r.Remaining() < 8u * (removed + added))
            return false;
        m.kind = static_cast<BoxItemsKind>(kind);
        if ((m.kind == BoxItemsKind::Request || IsLockKind(m.kind)) && removed + added != 0)
            return false;
        if (!IsLockKind(m.kind) && m.seq != 0)
            return false;
        if (m.kind == BoxItemsKind::Full && removed != 0)
            return false;
        m.removed.resize(removed);
        m.added.resize(added);
        for (auto* list : {&m.removed, &m.added})
            for (BoxItem& item : *list)
            {
                item.id = static_cast<int32_t>(r.U32());
                item.count = static_cast<int32_t>(r.U32());
                if (item.id < 1 || item.id >= kMaxItemId || item.count < 0 || item.count > 0xFFFF)
                    return false;
            }
        return r.Ok();
    }

    // ---- Restart (0x19C) -------------------------------------------------------------------------
    // Open items day (16 Dec 2026): a SyncSession made anew on one PC (the guest's Quit to title and rejoin) while the
    // other PC's goes on, on the same connection. A new session posts it before anything else, and the receiver starts
    // its counts of the sender's messages (and the flags' receive seq) again; a reply 0 is answered once with reply 1,
    // and the poster of either starts its own sent count again, so both directions count from the marker on.
    //   0x00 u8 reply (0: a new session; 1: the answer)  0x01 u8[3] 0
    struct SyncRestart
    {
        uint8_t reply = 0;
    };
    inline size_t EncodedSize(const SyncRestart&) { return 4; }
    inline void Write(Writer& w, const SyncRestart& m)
    {
        w.U8(m.reply);
        w.U8(0);
        w.U16(0);
    }
    inline bool Read(Reader& r, SyncRestart& m)
    {
        m.reply = r.U8();
        r.U8();
        r.U16();
        return r.Ok() && m.reply <= 1;
    }

    template <class T>
    std::vector<uint8_t> Encode(const T& m)
    {
        std::vector<uint8_t> out(EncodedSize(m));
        Writer w(out.data(), out.size());
        Write(w, m);
        out.resize(w.Size());
        return out;
    }

    // Decodes a whole payload: fails on a short payload or trailing bytes.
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
    void Post(Outbox& out, SyncMessage type, const T& m)
    {
        out.push_back(OutMessage{static_cast<uint16_t>(type), Encode(m)});
    }
}
