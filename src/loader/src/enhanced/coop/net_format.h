#pragma once

// Co-op wire format (no Windows dependency, so its tests also run on Linux).
//
// Every UDP datagram starts with a PacketHeader. The header kind says what follows:
//   Hello       guest -> host, a Hello body. Sent every 250 ms until the host answers.
//   HelloReply  host -> guest, a HelloReply body (accepted or rejected with a reason).
//   Data        both ways once connected: zero or more chunks (reliable fragments and unreliable
//               messages). A Data packet with no chunks is a keepalive that also carries acks.
//   Disconnect  both ways: the sender is leaving (no body).
//
// All integers are little-endian and every struct is written field by field (Writer/Reader below),
// so neither the compiler's padding nor the host byte order matter. The offsets in the comments
// are the wire offsets; the wiki page Co-op-Network documents the same layout.
//
// The first 8 bytes of the header (magic, protocol version, kind) never change between protocol
// versions, so a peer with another version can still be told why it is refused.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace enhanced::coop::net
{
    inline constexpr uint32_t kMagic = 0x4F435242u; // "BRCO" in wire order
    // 2: the header carries the host's connection epoch (0x14); HelloReply assigns it.
    // 3: LeechPieces (0x1CC) for the leech-form Marcus.
    // 4: TimerState (0x209) and TimerOp (0x20A): the host's TimeAttack timer.
    inline constexpr uint16_t kProtocolVersion = 29; // 5: TimerState.hostMs (M13); 6: NewGame, NewGameAck, OpeningSkip (M14); 7: JoinHold, JoinReady, JoinResume (#176); 8: LoadGame, Caption* (M19); 9: EnemyDied.seq (review S10); 10: RejectReason::StillConnected (review S6); 11: rooms (RoomNodes, room hashes) without the players' own nodes, TimerState refreshes unreliable; 12: the room state (PlayerRoom, NodeEvent, RoomNodes, ownership) keyed by the arrange list room (tr1f -> tr07); 13: PlayerState kStateFrozen (a spectator stops with the other player's characters); 14: PlayerState 4 (kStateDoor, the door's room, entry, model and direction); 15: HitEffect (the owner's enemy hit effects, 16 Dec 2026); 16: HelloReply.character is the host's choice (the character it doesn't control), the guest plays it (16 Dec 2026); 17: SwapGo, SwapReady, SwapCommit (hold to swap, swap.h, 16 Dec 2026); 18: ObjectState (room objects moved by the other player's action, a lift carrying the other player, 16 Dec 2026); 19: TeamStats (0x199, the results' kills, shots and recoveries are the team's) and BoxItems (0x19A, one item box for both players), 16 Dec 2026; 20: JoinSignal.flags kJoinLive (the host plays on during a join, 16 Dec 2026); 21: HitEffect.target and the enemies' attack effects, EffectSpawn (16 Dec 2026); 22: DeathReload (0x19B: the host reloads its last save after a game over, pause_death.h, 16 Dec 2026); 23: BoxItems kinds 3..6 and seq (the item box is one player's at a time: LockRequest, LockRelease, LockGrant, LockBusy; changes sent while the box is open) and ObjectState.flags kObjectPushed (pushed crates), 16 Dec 2026; 24: EnemyState of Marcus's 0x41 leech children (variant: parked / hidden) and of the Centurion (motion1 / frame1: its captive Rebecca's layer 0), 16 Dec 2026; 25: ItemFetch (0x20D: the other player's character gets a script's item on its own PC after a skipped CharChange2, pl0c T4), 16 Dec 2026; 26: Restart markers (sync 0x19C SyncRestart, story 0x20E, enemy 0x1CE): a session made anew on one PC restarts the other's receive seqs and the sync counts (16 Dec 2026); 27: BagProposal.moves (the owner places a give or an exchange in its own bag itself) and PlayerState 5 (the outfit and the map floor), 17 Dec 2026; 28: PlayerState kStateAway (a player spectating across rooms, spectate.h Away: its character waits where it left it) and the swap request that waits (swap.h), 17 Dec 2026; 29: DoorReady (0x20F: a together door goes once both players actioned it, the ready / cancel / go handshake), 17 Dec 2026
    inline constexpr uint16_t kDefaultPort = 27350;

    // Largest datagram we send. Below the 1280-byte IPv6 minimum MTU less IP/UDP headers, so no
    // router fragments it and Steam's 1200-byte limit (a later transport) fits too.
    inline constexpr size_t kMaxPacketSize = 1200;
    // Payload of every reliable fragment but the last; the receiver places fragment i at
    // i * kFragmentPayload, so it is fixed by the protocol.
    inline constexpr size_t kFragmentPayload = 1024;
    inline constexpr size_t kMaxFragments = 512;
    // Largest reliable message: 512 KiB (a save snapshot is 0x1C850 bytes).
    inline constexpr size_t kMaxReliableSize = kMaxFragments * kFragmentPayload;

    enum class PacketKind : uint8_t
    {
        Hello = 1,
        HelloReply = 2,
        Data = 3,
        Disconnect = 4,
    };

    // Message type ids, shared by reliable and unreliable messages. Ids below kFirstGameMessage
    // belong to the network layer; the game side defines its own ids from kFirstGameMessage up
    // (PlayerState, Flag, Snapshot, ...) in its own header.
    enum class MessageType : uint16_t
    {
        None = 0,
        Hello = 1,      // body of a Hello packet
        HelloReply = 2, // body of a HelloReply packet
        // 0x03 - 0xFF: reserved for the network layer.
    };
    inline constexpr uint16_t kFirstGameMessage = 0x100;

    enum class Role : uint8_t
    {
        Host = 0,
        Guest = 1,
    };

    // The character a player controls. The host keeps the one it controls (Rebecca from the title); the guest gets
    // the other one in the HelloReply (protocol 16).
    enum class Character : uint8_t
    {
        Rebecca = 0,
        Billy = 1,
    };

    enum class RejectReason : uint8_t
    {
        None = 0,
        ProtocolVersion = 1,
        ExeBuild = 2,
        LoaderVersion = 3,
        ModsHash = 4,
        Full = 5,         // the host already has a guest
        RoleConflict = 6, // a host connected to a host
        Malformed = 7,
        StaleSession = 8, // the Hello's session was accepted before: the guest retries with a new one
        StillConnected = 9, // the host's guest on the same IP / SteamID is still active: the guest retries a while (review S6)
    };

    inline const char* RejectReasonName(RejectReason r)
    {
        switch (r)
        {
        case RejectReason::None: return "none";
        case RejectReason::ProtocolVersion: return "protocol version";
        case RejectReason::ExeBuild: return "exe build";
        case RejectReason::LoaderVersion: return "loader version";
        case RejectReason::ModsHash: return "mods";
        case RejectReason::Full: return "host full";
        case RejectReason::RoleConflict: return "role conflict";
        case RejectReason::Malformed: return "malformed";
        case RejectReason::StaleSession: return "stale session";
        case RejectReason::StillConnected: return "still connected";
        }
        return "unknown";
    }

    // ---- Sequence numbers ---------------------------------------------------------------------

    // a is newer than b, for 16-bit numbers that wrap (a half-range window, RFC 1982 style).
    inline constexpr bool SeqGreater(uint16_t a, uint16_t b)
    {
        return a != b && static_cast<uint16_t>(a - b) < 0x8000;
    }
    inline constexpr bool SeqGreaterOrEqual(uint16_t a, uint16_t b)
    {
        return a == b || SeqGreater(a, b);
    }

    // ---- Little-endian packing ----------------------------------------------------------------

    class Writer
    {
    public:
        Writer(uint8_t* data, size_t capacity) : m_data(data), m_capacity(capacity) {}

        void U8(uint8_t v) { Put(&v, 1); }
        void U16(uint16_t v)
        {
            uint8_t b[2] = {static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8)};
            Put(b, 2);
        }
        void U32(uint32_t v)
        {
            uint8_t b[4] = {static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v >> 16),
                            static_cast<uint8_t>(v >> 24)};
            Put(b, 4);
        }
        void U64(uint64_t v)
        {
            U32(static_cast<uint32_t>(v));
            U32(static_cast<uint32_t>(v >> 32));
        }
        void Bytes(const void* p, size_t n) { Put(p, n); }
        // A fixed-size, zero-padded string field (always NUL-terminated on the wire).
        void FixedString(const char* s, size_t fieldSize)
        {
            size_t n = 0;
            while (s != nullptr && n + 1 < fieldSize && s[n] != '\0')
                n++;
            Put(s, n);
            for (size_t i = n; i < fieldSize; i++)
                U8(0);
        }

        size_t Size() const { return m_pos; }
        size_t Remaining() const { return m_ok ? m_capacity - m_pos : 0; }
        bool Ok() const { return m_ok; }

    private:
        void Put(const void* p, size_t n)
        {
            if (!m_ok || n > m_capacity - m_pos)
            {
                m_ok = false;
                return;
            }
            if (n != 0)
                std::memcpy(m_data + m_pos, p, n);
            m_pos += n;
        }

        uint8_t* m_data;
        size_t m_capacity;
        size_t m_pos = 0;
        bool m_ok = true;
    };

    class Reader
    {
    public:
        Reader(const uint8_t* data, size_t size) : m_data(data), m_size(size) {}

        uint8_t U8()
        {
            uint8_t b = 0;
            Get(&b, 1);
            return b;
        }
        uint16_t U16()
        {
            uint8_t b[2] = {};
            Get(b, 2);
            return static_cast<uint16_t>(b[0] | (b[1] << 8));
        }
        uint32_t U32()
        {
            uint8_t b[4] = {};
            Get(b, 4);
            return static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
                   (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
        }
        uint64_t U64()
        {
            uint64_t lo = U32();
            uint64_t hi = U32();
            return lo | (hi << 32);
        }
        // Points at the next n bytes and skips them (nullptr if there aren't enough).
        const uint8_t* Skip(size_t n)
        {
            if (!m_ok || n > m_size - m_pos)
            {
                m_ok = false;
                return nullptr;
            }
            const uint8_t* p = m_data + m_pos;
            m_pos += n;
            return p;
        }
        // Reads a fixed-size string field into out (fieldSize bytes), forcing a terminator.
        void FixedString(char* out, size_t fieldSize)
        {
            Get(out, fieldSize);
            if (fieldSize != 0)
                out[fieldSize - 1] = '\0';
        }

        size_t Remaining() const { return m_ok ? m_size - m_pos : 0; }
        bool Ok() const { return m_ok; }

    private:
        void Get(void* p, size_t n)
        {
            if (!m_ok || n > m_size - m_pos)
            {
                m_ok = false;
                std::memset(p, 0, n);
                return;
            }
            std::memcpy(p, m_data + m_pos, n);
            m_pos += n;
        }

        const uint8_t* m_data;
        size_t m_size;
        size_t m_pos = 0;
        bool m_ok = true;
    };

    // ---- Packet header ------------------------------------------------------------------------

    // Wire layout (24 bytes):
    //   0x00 u32 magic          kMagic
    //   0x04 u16 protocol       kProtocolVersion
    //   0x06 u8  kind           PacketKind
    //   0x07 u8  flags          0 (reserved)
    //   0x08 u32 session        chosen by the guest for each connection attempt, never 0
    //   0x0C u16 sequence       this packet's number (Data only; 0 otherwise)
    //   0x0E u16 ack            newest Data packet number received from the peer
    //   0x10 u32 ackBits        bit i set: packet (ack - 1 - i) was received too
    //   0x14 u32 epoch          chosen by the host for each connection it accepts, never 0; sent
    //                           in the HelloReply that accepts the guest and in every Data and
    //                           Disconnect of that connection (0 in Hello and in refusals). A packet
    //                           whose (session, epoch) is not the current connection's is dropped,
    //                           so nothing sent on an earlier connection reaches a later one, even
    //                           if a guest picked the same session id again.
    struct PacketHeader
    {
        uint32_t magic = kMagic;
        uint16_t protocol = kProtocolVersion;
        PacketKind kind = PacketKind::Data;
        uint8_t flags = 0;
        uint32_t session = 0;
        uint16_t sequence = 0;
        uint16_t ack = 0;
        uint32_t ackBits = 0;
        uint32_t epoch = 0;
    };
    inline constexpr size_t kPacketHeaderSize = 24;

    inline void WriteHeader(Writer& w, const PacketHeader& h)
    {
        w.U32(h.magic);
        w.U16(h.protocol);
        w.U8(static_cast<uint8_t>(h.kind));
        w.U8(h.flags);
        w.U32(h.session);
        w.U16(h.sequence);
        w.U16(h.ack);
        w.U32(h.ackBits);
        w.U32(h.epoch);
    }

    // Reads any header with our magic; the caller checks protocol and kind. A header of another
    // protocol version may be shorter (version 1 had no epoch): only its first 8 bytes are
    // meaningful then, and they are enough to refuse it.
    inline bool ReadHeader(Reader& r, PacketHeader& h)
    {
        h.magic = r.U32();
        h.protocol = r.U16();
        h.kind = static_cast<PacketKind>(r.U8());
        h.flags = r.U8();
        h.session = r.U32();
        h.sequence = r.U16();
        h.ack = r.U16();
        h.ackBits = r.U32();
        if (h.protocol != kProtocolVersion && r.Remaining() < 4)
        {
            h.epoch = 0;
            return r.Ok() && h.magic == kMagic;
        }
        h.epoch = r.U32();
        return r.Ok() && h.magic == kMagic;
    }

    // ---- Data packet chunks -------------------------------------------------------------------

    enum class ChunkKind : uint8_t
    {
        Reliable = 1,   // one fragment of a reliable ordered message
        Unreliable = 2, // a whole unreliable sequenced message
    };

    // Reliable fragment (12-byte header, then `length` bytes):
    //   0x00 u8  kind           ChunkKind::Reliable
    //   0x01 u8  reserved       0
    //   0x02 u16 type           message type (the same in every fragment of a message)
    //   0x04 u16 messageSeq     reliable message number, +1 per message, wraps
    //   0x06 u16 fragmentIndex  0 .. fragmentCount-1; data goes at fragmentIndex * kFragmentPayload
    //   0x08 u16 fragmentCount  1 .. kMaxFragments
    //   0x0A u16 length         kFragmentPayload for all but the last fragment
    struct FragmentHeader
    {
        uint16_t type = 0;
        uint16_t messageSeq = 0;
        uint16_t fragmentIndex = 0;
        uint16_t fragmentCount = 1;
        uint16_t length = 0;
    };
    inline constexpr size_t kFragmentHeaderSize = 12;

    // Unreliable message (8-byte header, then `length` bytes):
    //   0x00 u8  kind           ChunkKind::Unreliable
    //   0x01 u8  reserved       0
    //   0x02 u16 type           message type
    //   0x04 u16 sequence       per message type, +1 per message; older ones are dropped
    //   0x06 u16 length
    struct UnreliableHeader
    {
        uint16_t type = 0;
        uint16_t sequence = 0;
        uint16_t length = 0;
    };
    inline constexpr size_t kUnreliableHeaderSize = 8;
    // Largest unreliable message (it must fit in one packet with its header).
    inline constexpr size_t kMaxUnreliableSize = kMaxPacketSize - kPacketHeaderSize - kUnreliableHeaderSize;

    inline void WriteFragmentHeader(Writer& w, const FragmentHeader& f)
    {
        w.U8(static_cast<uint8_t>(ChunkKind::Reliable));
        w.U8(0);
        w.U16(f.type);
        w.U16(f.messageSeq);
        w.U16(f.fragmentIndex);
        w.U16(f.fragmentCount);
        w.U16(f.length);
    }

    // After the kind byte has been read.
    inline void ReadFragmentHeader(Reader& r, FragmentHeader& f)
    {
        r.U8();
        f.type = r.U16();
        f.messageSeq = r.U16();
        f.fragmentIndex = r.U16();
        f.fragmentCount = r.U16();
        f.length = r.U16();
    }

    // The fragment header describes a valid piece of a message (index, count and length agree).
    // An empty message is one fragment of length 0.
    inline bool FragmentValid(const FragmentHeader& f)
    {
        if (f.fragmentCount == 0 || f.fragmentCount > kMaxFragments || f.fragmentIndex >= f.fragmentCount)
            return false;
        if (f.fragmentIndex + 1 < f.fragmentCount)
            return f.length == kFragmentPayload;
        return f.length <= kFragmentPayload && (f.length != 0 || f.fragmentCount == 1);
    }

    inline void WriteUnreliableHeader(Writer& w, const UnreliableHeader& u)
    {
        w.U8(static_cast<uint8_t>(ChunkKind::Unreliable));
        w.U8(0);
        w.U16(u.type);
        w.U16(u.sequence);
        w.U16(u.length);
    }

    inline void ReadUnreliableHeader(Reader& r, UnreliableHeader& u)
    {
        r.U8();
        u.type = r.U16();
        u.sequence = r.U16();
        u.length = r.U16();
    }

    // ---- Handshake ----------------------------------------------------------------------------

    // Hello (124 bytes), the body of a Hello packet:
    //   0x00 u16      protocolVersion  kProtocolVersion
    //   0x02 u8       role             Role::Guest (a host never sends Hello)
    //   0x03 u8       reserved
    //   0x04 char[64] exeBuild         "MasterRelease Jan 28 2025 ..." from the exe
    //   0x44 char[16] loaderVersion    git sha of the loader build
    //   0x54 u64      modsHash         hash of the loaded mods (0 = unknown)
    //   0x5C char[32] playerName       UTF-8
    struct Hello
    {
        uint16_t protocolVersion = kProtocolVersion;
        Role role = Role::Guest;
        char exeBuild[64] = {};
        char loaderVersion[16] = {};
        uint64_t modsHash = 0;
        char playerName[32] = {};
    };
    inline constexpr size_t kHelloSize = 124;

    inline void WriteHello(Writer& w, const Hello& h)
    {
        w.U16(h.protocolVersion);
        w.U8(static_cast<uint8_t>(h.role));
        w.U8(0);
        w.FixedString(h.exeBuild, sizeof(h.exeBuild));
        w.FixedString(h.loaderVersion, sizeof(h.loaderVersion));
        w.U64(h.modsHash);
        w.FixedString(h.playerName, sizeof(h.playerName));
    }

    inline bool ReadHello(Reader& r, Hello& h)
    {
        h.protocolVersion = r.U16();
        h.role = static_cast<Role>(r.U8());
        r.U8();
        r.FixedString(h.exeBuild, sizeof(h.exeBuild));
        r.FixedString(h.loaderVersion, sizeof(h.loaderVersion));
        h.modsHash = r.U64();
        r.FixedString(h.playerName, sizeof(h.playerName));
        return r.Ok();
    }

    // HelloReply (136 bytes), the body of a HelloReply packet:
    //   0x00 u8       accepted         1 or 0
    //   0x01 u8       reason           RejectReason (None when accepted)
    //   0x02 u8       role             the role assigned to the guest (Role::Guest)
    //   0x03 u8       character        the guest's character: the one the host doesn't control (protocol 16)
    //   0x04 u16      protocolVersion  the host's
    //   0x06 u16      reserved
    //   0x08 char[96] reasonText       why it was refused, for both logs ("" when accepted)
    //   0x68 char[32] hostName         the host player's name
    struct HelloReply
    {
        bool accepted = false;
        RejectReason reason = RejectReason::None;
        Role role = Role::Guest;
        Character character = Character::Billy;
        uint16_t protocolVersion = kProtocolVersion;
        char reasonText[96] = {};
        char hostName[32] = {};
    };
    inline constexpr size_t kHelloReplySize = 136;

    inline void WriteHelloReply(Writer& w, const HelloReply& h)
    {
        w.U8(h.accepted ? 1 : 0);
        w.U8(static_cast<uint8_t>(h.reason));
        w.U8(static_cast<uint8_t>(h.role));
        w.U8(static_cast<uint8_t>(h.character));
        w.U16(h.protocolVersion);
        w.U16(0);
        w.FixedString(h.reasonText, sizeof(h.reasonText));
        w.FixedString(h.hostName, sizeof(h.hostName));
    }

    inline bool ReadHelloReply(Reader& r, HelloReply& h)
    {
        h.accepted = r.U8() != 0;
        h.reason = static_cast<RejectReason>(r.U8());
        h.role = static_cast<Role>(r.U8());
        h.character = static_cast<Character>(r.U8());
        h.protocolVersion = r.U16();
        r.U16();
        r.FixedString(h.reasonText, sizeof(h.reasonText));
        r.FixedString(h.hostName, sizeof(h.hostName));
        return r.Ok();
    }

    // snprintf without <cstdio>'s locale or MSVC's _s variants: copies a, b, c into out.
    inline void JoinText(char* out, size_t size, const char* a, const char* b = "", const char* c = "",
                         const char* d = "", const char* e = "")
    {
        size_t n = 0;
        for (const char* part : {a, b, c, d, e})
            for (; part != nullptr && *part != '\0' && n + 1 < size; part++)
                out[n++] = *part;
        if (size != 0)
            out[n] = '\0';
    }

    // The host's decision on a guest's Hello. Pure, so the rules are unit tested.
    // `local` holds the host's own exe build, loader version, mods hash and name.
    // `guestCharacter`: the character the guest plays (the one the host doesn't control).
    inline HelloReply EvaluateHello(const Hello& local, const Hello& remote, bool hostHasOtherGuest,
                                    Character guestCharacter = Character::Billy)
    {
        HelloReply reply;
        reply.role = Role::Guest;
        reply.character = guestCharacter == Character::Rebecca ? Character::Rebecca : Character::Billy;
        JoinText(reply.hostName, sizeof(reply.hostName), local.playerName);
        auto reject = [&](RejectReason why, const char* what, const char* mine, const char* theirs) {
            reply.accepted = false;
            reply.reason = why;
            if (mine != nullptr)
                JoinText(reply.reasonText, sizeof(reply.reasonText), what, ": host has ", mine, ", guest has ", theirs);
            else
                JoinText(reply.reasonText, sizeof(reply.reasonText), what);
            return reply;
        };
        if (remote.protocolVersion != local.protocolVersion)
            return reject(RejectReason::ProtocolVersion, "different co-op protocol version (update Enhanced)", nullptr,
                          nullptr);
        if (remote.role != Role::Guest)
            return reject(RejectReason::RoleConflict, "both players are set to role=host", nullptr, nullptr);
        if (std::strcmp(remote.exeBuild, local.exeBuild) != 0)
            return reject(RejectReason::ExeBuild, "different game exe", local.exeBuild, remote.exeBuild);
        if (std::strcmp(remote.loaderVersion, local.loaderVersion) != 0)
            return reject(RejectReason::LoaderVersion, "different Enhanced version", local.loaderVersion,
                          remote.loaderVersion);
        if (remote.modsHash != local.modsHash)
            return reject(RejectReason::ModsHash, "different mods (install the host's mods)", nullptr, nullptr);
        if (hostHasOtherGuest)
            return reject(RejectReason::Full, "the host already has a guest", nullptr, nullptr);
        reply.accepted = true;
        reply.reason = RejectReason::None;
        return reply;
    }

    // ---- Hashing ------------------------------------------------------------------------------

    // FNV-1a, 64-bit: the mods hash and other cheap fingerprints.
    inline constexpr uint64_t kFnvOffset = 0xCBF29CE484222325ull;
    inline uint64_t Fnv1a64(const void* data, size_t size, uint64_t hash = kFnvOffset)
    {
        auto p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < size; i++)
        {
            hash ^= p[i];
            hash *= 0x100000001B3ull;
        }
        return hash;
    }
}
