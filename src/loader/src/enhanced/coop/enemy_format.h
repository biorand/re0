#pragma once

// Co-op enemies: wire format (issue #139, milestone M5). Pure C++, no Windows and no game memory:
// the glue copies unit fields into these structs and writes received ones back.
//
// Message ids 0x1C0..0x1FF belong to enemies and combat (this file and combat_format.h); 0x100..0x17F
// are game_format.h's, 0x180..0x1BF sync_format.h's. Integers are little-endian, written field by
// field with net::Writer/Reader; the offsets below are wire offsets. The wiki page Co-op-Network
// ("Enemy and combat sync (design)") documents the same layout, and Co-op ("Enemies (static)",
// "Enemy puppets (static)") the unit fields (Jan 28 2025 build).
//
// Unit fields (uEnemyBase, offsets from the unit):
//   +0x40 pos, +0x50 quat, +0x110 mesh bits, +0x4A4 layer 0 packed motion, +0x4EC layer 0 frame,
//   +0x5E4 / +0x62C layer 1, +0xFF0 arrange slot, +0x1004 motion speed, +0x1030 life,
//   +0x67A4 routine, +0x67A8 sub, +0x67B0 arg, +0x67C8 pose, +0x6840..+0x684C attr words,
//   +0x6860 last attacker, +0x6864 last weapon, +0x6A0C state, +0x6AB0 variant (zombie),
//   +0x6B80 target (zombie).

#include "game_format.h"
#include "net_format.h"
#include "sync_format.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

namespace enhanced::coop::enemy
{
    using net::Reader;
    using net::Writer;
    using sync::Outbox;
    using sync::OutMessage;

    // ---- Message ids ----------------------------------------------------------------------------

    enum class EnemyMessage : uint16_t
    {
        // 0x1C0..0x1C7: EnemyRoomBatch part 0..7 (unreliable). One id per part, because the
        // unreliable channel drops a message older than the newest one of the same type: parts of
        // one batch would otherwise drop each other when reordered.
        RoomBatch = 0x1C0,
        SpawnInfo = 0x1C8,    // reliable: the owner's roster of a room
        Handoff = 0x1C9,      // reliable: the old owner's last states when a room changes owner
        Died = 0x1CA,         // reliable: an owned enemy died
        SpawnRequest = 0x1CB, // reliable: the non-owner asks for the roster again
        LeechPieces = 0x1CC,  // unreliable: the leech pieces of an owned leech-form Marcus (0x43)
        BossState = 0x1CD,    // unreliable: a boss's own state words (the Queen Leech, 0x47)
        Restart = 0x1CE,      // reliable: a new EnemySync on the sender: its seqs start again (EnemyRestart)
        // 0x1CF reserved.
        // 0x1D0..0x1DF: combat_format.h.
        // 0x1E0..0x1FF reserved.
    };
    inline constexpr uint16_t kFirstEnemyMessage = 0x1C0;
    inline constexpr uint16_t kLastEnemyMessage = 0x1FF;
    inline constexpr uint8_t kMaxBatchParts = 8;
    inline constexpr bool IsEnemyMessage(uint16_t type) { return type >= kFirstEnemyMessage && type <= kLastEnemyMessage; }
    inline constexpr bool IsBatchMessage(uint16_t type)
    {
        return type >= static_cast<uint16_t>(EnemyMessage::RoomBatch) &&
               type < static_cast<uint16_t>(EnemyMessage::RoomBatch) + kMaxBatchParts;
    }

    inline constexpr uint16_t kNoRoom = sync::kNoRoom;
    inline constexpr uint16_t kNoSlot = 0xFFFF;
    inline constexpr uint16_t kArrangeSlots = 0x4E8; // 1256 arrange nodes (sArrange)

    // Characters on the wire, as in PlayerState: 0 none, 1 Rebecca, 2 Billy, 3 something else
    // (an enemy, an explosion, a projectile whose shooter is unknown).
    inline constexpr uint8_t kNoCharacter = 0;
    inline constexpr uint8_t kRebecca = 1;
    inline constexpr uint8_t kBilly = 2;
    inline constexpr uint8_t kOtherAttacker = 3;

    // ---- Net id ---------------------------------------------------------------------------------

    // Which enemy. Units spawned from the arrange table (sArrange::loadCharRaw 0x410BB0) are their
    // arrange slot (+0xFF0, 0..1255): the same table and save give the same slots on both PCs.
    // Children (arrangeSlot -1, created by their parent with sGameChara::create 0x51FA40/0x51FA20)
    // are (parent's slot, child type, index in the parent's array), e.g. Marcus 0x43 -> 0x45 at
    // +0x728C (index 0) and +0x729C + i*0x10 (index 1 + i). `room` is the room the enemy is in
    // (routing: its owner); the slot alone already identifies the unit.
    //
    // Wire (4 bytes, room carried separately): u16 slot, u8 childType (0 = not a child), u8 index.
    struct EnemyNetId
    {
        uint16_t room = kNoRoom;
        uint16_t slot = kNoSlot;
        uint8_t childType = 0;
        uint8_t childIndex = 0;

        static EnemyNetId Arranged(uint16_t room, uint16_t slot) { return EnemyNetId{room, slot, 0, 0}; }
        static EnemyNetId Child(uint16_t room, uint16_t parentSlot, uint8_t type, uint8_t index)
        {
            return EnemyNetId{room, parentSlot, type, index};
        }

        bool IsChild() const { return childType != 0; }
        bool Valid() const { return slot < kArrangeSlots; }
        // Unique per unit (the room isn't part of it).
        uint32_t Key() const
        {
            return (static_cast<uint32_t>(slot) << 16) | (static_cast<uint32_t>(childType) << 8) | childIndex;
        }
        bool operator==(const EnemyNetId& o) const { return Key() == o.Key(); }
        bool operator<(const EnemyNetId& o) const { return Key() < o.Key(); }
    };
    inline constexpr size_t kNetIdSize = 4;

    inline void WriteNetId(Writer& w, const EnemyNetId& id)
    {
        w.U16(id.slot);
        w.U8(id.childType);
        w.U8(id.childIndex);
    }
    inline void ReadNetId(Reader& r, EnemyNetId& id, uint16_t room)
    {
        id.room = room;
        id.slot = r.U16();
        id.childType = r.U8();
        id.childIndex = r.U8();
    }

    // A room id from the network: one of the game's rooms (review finding 4: kNoRoom alone was refused,
    // and any other id keyed the receiver's maps).
    inline bool BadRoom(uint16_t room) { return room >= sync::kRoomCount; }

    inline bool Finite(const float* v, size_t n)
    {
        for (size_t i = 0; i < n; i++)
            if (!std::isfinite(v[i]))
                return false;
        return true;
    }
    inline void WriteF32(Writer& w, float f) { w.U32(game::FloatBits(f)); }
    inline float ReadF32(Reader& r) { return game::BitsFloat(r.U32()); }

    // ---- EnemyState -------------------------------------------------------------------------------

    // EnemyState::state bits that are never copied to a puppet (Co-op "What a puppet needs"):
    // 0x40000 reposition request (would teleport it to its home position), 0x80000 death reported,
    // 0x1000000 crit roll, 0x2000000 hit this frame. Written masked.
    inline constexpr uint32_t kStateNoCopy = 0x40000 | 0x80000 | 0x1000000 | 0x2000000;
    inline constexpr uint32_t kStateDead = 0x8; // dead / finished (state |= 3 | 0xC0 | 8 on death)
    inline constexpr uint32_t kStateHitThisFrame = 0x2000000;

    // EnemyState::flags
    inline constexpr uint8_t kEnemyHidden = 0x01;       // hidden (any hide reason)
    inline constexpr uint8_t kEnemyNoCollision = 0x02;  // +0x16EC bit 0 (corpse)
    // +0x16EC bit 3: no push between it and the characters. A leech-form Marcus has it while it
    // grabs Rebecca; a puppet without it was pushed 8-13 units out of her every frame (M7/M11, M12).
    inline constexpr uint8_t kEnemyNoCharaPush = 0x04;

    // One enemy as its room owner sees it. Sent ~20 Hz in EnemyRoomBatch (unreliable), and in
    // full in EnemyHandoff / EnemyDied (reliable).
    //
    // Wire layout (88 bytes):
    //   0x00 u16  slot          net id (EnemyNetId, room from the message)
    //   0x02 u8   childType
    //   0x03 u8   childIndex
    //   0x04 u8   type          chara type (0x10 zombie, 0x2A Cerberus, ...)
    //   0x05 u8   flags         kEnemy*
    //   0x06 u8   routine       +0x67A4 (0..4)
    //   0x07 u8   sub           +0x67A8
    //   0x08 f32  pos[3]        +0x40
    //   0x14 f32  yaw           radians, 2 * atan2(qy, qw) of +0x50 (setYaw 0x71AC90)
    //   0x18 u16  motion0       layer 0 packed motion +0x4A4 (0xFFFF none)
    //   0x1A u16  motion1       layer 1 packed motion +0x5E4 (0xFFFF none)
    //   0x1C f32  frame0        +0x4EC
    //   0x20 f32  frame1        +0x62C (motion1 / frame1: Marcus 0x43 his body's layer 0, the Centurion 0x3A its captive
    //                           Rebecca's layer 0; neither uses layer 1)
    //   0x24 f32  speed         motion speed +0x1004 (cMotionCtrl +0x0C; vtable +0xCC sets it)
    //   0x28 i16  hp            +0x1030
    //   0x2A u8   target        +0x6B80 as a character (0 none, 1 Rebecca, 2 Billy), look-at only
    //   0x2B u8   variant       +0x6AB0 (zombie), +0x6AE8 surface (giant spider 0x34); Marcus's leech
    //                           child (0x41): LeechVariant (parked in Marcus, hidden); 0 for others
    //   0x2C u32  attr[4]       +0x6840, +0x6844, +0x6848, +0x684C
    //   0x3C u32  state         +0x6A0C & ~kStateNoCopy
    //   0x40 u32  meshBits[2]   +0x110, +0x114 (model part n = bit n)
    //   0x48 u32  arg           +0x67B0 (setAction's 4th argument; for a takeover)
    //   0x4C u8   pose          +0x67C8 (spawn pose; 0x80 = head gone)
    //   0x4D u8   lastAttacker  +0x6860 as a character (kNoCharacter, kRebecca, kBilly, kOther...)
    //   0x4E u16  lastWeapon    +0x6864
    //   0x50 i16  rot[4]        +0x50 quaternion x, y, z, w times 32767 (PackRotation): a spider
    //                           on a wall or ceiling is tilted, which yaw alone loses
    struct EnemyState
    {
        EnemyNetId id;
        uint8_t type = 0;
        uint8_t flags = 0;
        uint8_t routine = 0;
        uint8_t sub = 0;
        float pos[3] = {};
        float yaw = 0;
        uint16_t motion0 = 0xFFFF;
        uint16_t motion1 = 0xFFFF;
        float frame0 = 0;
        float frame1 = 0;
        float speed = 1;
        int16_t hp = 0;
        uint8_t target = kNoCharacter;
        uint8_t variant = 0;
        uint32_t attr[4] = {};
        uint32_t state = 0;
        uint32_t meshBits[2] = {};
        uint32_t arg = 0;
        uint8_t pose = 0;
        uint8_t lastAttacker = kNoCharacter;
        uint16_t lastWeapon = 0;
        int16_t rot[4] = {};

        bool Dead() const { return hp <= 0 || (state & kStateDead) != 0; }
        bool operator==(const EnemyState&) const = default;
    };
    inline constexpr size_t kEnemyStateSize = 88;

    // Marcus's leech children (0x41) in EnemyState::variant: bit 0 parked in Marcus (its act flag +0x67C4 is
    // 0xFFFF, ready to be thrown: Marcus's update keeps it on him and its next throw picks it), bit 1 hidden by
    // Marcus (+0xFC8 hide reason 0x2, setModelVisible(1, ...)). Neither is written by the leech's routines, which a
    // puppet skips, and Marcus's own throw code on the other PC runs from piece flags that arrive late.
    inline constexpr uint8_t kLeechParked = 0x01, kLeechHidden = 0x02;
    inline constexpr uint32_t kLeechActParked = 0xFFFF, kLeechHideBit = 0x2;
    constexpr uint8_t LeechVariant(uint32_t actFlg, uint32_t modelHide)
    {
        return static_cast<uint8_t>((actFlg == kLeechActParked ? kLeechParked : 0) | ((modelHide & kLeechHideBit) != 0 ? kLeechHidden : 0));
    }
    constexpr uint32_t LeechActFlg(uint8_t variant) { return (variant & kLeechParked) != 0 ? kLeechActParked : 0; }
    constexpr bool LeechHidden(uint8_t variant) { return (variant & kLeechHidden) != 0; }

    inline void WriteEnemyState(Writer& w, const EnemyState& s)
    {
        WriteNetId(w, s.id);
        w.U8(s.type);
        w.U8(s.flags);
        w.U8(s.routine);
        w.U8(s.sub);
        for (float p : s.pos)
            WriteF32(w, p);
        WriteF32(w, s.yaw);
        w.U16(s.motion0);
        w.U16(s.motion1);
        WriteF32(w, s.frame0);
        WriteF32(w, s.frame1);
        WriteF32(w, s.speed);
        w.U16(static_cast<uint16_t>(s.hp));
        w.U8(s.target);
        w.U8(s.variant);
        for (uint32_t a : s.attr)
            w.U32(a);
        w.U32(s.state & ~kStateNoCopy);
        w.U32(s.meshBits[0]);
        w.U32(s.meshBits[1]);
        w.U32(s.arg);
        w.U8(s.pose);
        w.U8(s.lastAttacker);
        w.U16(s.lastWeapon);
        for (int16_t q : s.rot)
            w.U16(static_cast<uint16_t>(q));
    }

    // False if short, or a float is not finite (never put NaN into a unit), or the id is bad.
    inline bool ReadEnemyState(Reader& r, EnemyState& s, uint16_t room)
    {
        ReadNetId(r, s.id, room);
        s.type = r.U8();
        s.flags = r.U8();
        s.routine = r.U8();
        s.sub = r.U8();
        for (float& p : s.pos)
            p = ReadF32(r);
        s.yaw = ReadF32(r);
        s.motion0 = r.U16();
        s.motion1 = r.U16();
        s.frame0 = ReadF32(r);
        s.frame1 = ReadF32(r);
        s.speed = ReadF32(r);
        s.hp = static_cast<int16_t>(r.U16());
        s.target = r.U8();
        s.variant = r.U8();
        for (uint32_t& a : s.attr)
            a = r.U32();
        s.state = r.U32() & ~kStateNoCopy;
        s.meshBits[0] = r.U32();
        s.meshBits[1] = r.U32();
        s.arg = r.U32();
        s.pose = r.U8();
        s.lastAttacker = r.U8();
        s.lastWeapon = r.U16();
        for (int16_t& q : s.rot)
            q = static_cast<int16_t>(r.U16());
        if (!r.Ok() || !s.id.Valid() || s.routine > 4)
            return false;
        const float f[] = {s.pos[0], s.pos[1], s.pos[2], s.yaw, s.frame0, s.frame1, s.speed};
        return Finite(f, std::size(f));
    }

    // ---- Rotation ---------------------------------------------------------------------------------

    // A unit quaternion (+0x50: x, y, z, w) as EnemyState::rot.
    inline void PackRotation(const float q[4], int16_t out[4])
    {
        for (int i = 0; i < 4; i++)
        {
            float v = std::isfinite(q[i]) ? std::clamp(q[i], -1.0f, 1.0f) : 0.0f;
            out[i] = static_cast<int16_t>(std::lround(v * 32767.0f));
        }
    }

    // Between two rotations (the short way, normalized again in PuppetRotation).
    inline void LerpRotation(const int16_t a[4], const int16_t b[4], float t, int16_t out[4])
    {
        int dot = 0;
        for (int i = 0; i < 4; i++)
            dot += a[i] * b[i];
        float sign = dot < 0 ? -1.0f : 1.0f;
        for (int i = 0; i < 4; i++)
        {
            float v = a[i] + (sign * b[i] - a[i]) * t;
            out[i] = static_cast<int16_t>(std::lround(std::clamp(v, -32767.0f, 32767.0f)));
        }
    }

    // Tilt (x or z of the quaternion) above which a puppet takes the owner's whole rotation:
    // about 2.3 degrees. A unit on the floor stays under 0.01.
    inline constexpr float kTiltedRotation = 0.02f;

    // The quaternion a puppet gets (w >= 0, as 0x719F20 leaves it): the owner's whole rotation
    // when the owner's unit is tilted (a spider on a wall or ceiling), else a turn about Y by
    // `yaw`. setYaw (0x71AC90) changes only the yaw of the unit's own rotation, so a puppet kept
    // the tilt it had last time it was tilted: a spider back on the floor stood on its side, 70
    // units up and 30 off (dm00, Dec 2026).
    inline void PuppetRotation(const int16_t rot[4], float yaw, float out[4])
    {
        float q[4];
        float n = 0;
        for (int i = 0; i < 4; i++)
        {
            q[i] = rot[i] / 32767.0f;
            n += q[i] * q[i];
        }
        bool tilted = n > 0.25f && (std::fabs(q[0]) > kTiltedRotation || std::fabs(q[2]) > kTiltedRotation);
        if (!tilted)
        {
            float y = std::isfinite(yaw) ? yaw : 0.0f;
            q[0] = 0;
            q[1] = std::sin(y * 0.5f);
            q[2] = 0;
            q[3] = std::cos(y * 0.5f);
            n = 1;
        }
        float inv = (q[3] < 0 ? -1.0f : 1.0f) / std::sqrt(n);
        for (int i = 0; i < 4; i++)
            out[i] = q[i] * inv;
    }

    // ---- EnemyRoomBatch (0x1C0 + part, unreliable) ------------------------------------------------

    // The owner's enemies of one room, sampled together. Split into parts so each fits in one
    // unreliable message (net::kMaxUnreliableSize, 1168 bytes): 13 states per part, at most 8
    // parts (104 enemies). Every part carries the whole header, so each is usable on its own.
    //
    // Wire layout (20 + 88n bytes):
    //   0x00 u8   version       kBatchVersion
    //   0x01 u8   part          0..partCount-1 (also the message id - 0x1C0)
    //   0x02 u8   partCount     1..8
    //   0x03 u8   count         n (1..13; 0 only for a room with no enemies, part 0 of 1)
    //   0x04 u16  room
    //   0x06 u16  rosterVersion the newest EnemySpawnInfo the owner sent for this room
    //   0x08 u32  seq           owner's batch sequence (+1 per sample, shared by its parts)
    //   0x0C u32  timeMs        owner's clock at the sample
    //   0x10 u32  hitAck        newest EnemyHit seq the owner has applied from the receiver
    //   0x14 n × EnemyState
    inline constexpr uint8_t kBatchVersion = 2; // 2: EnemyState rot
    inline constexpr size_t kBatchHeaderSize = 20;
    inline constexpr size_t kStatesPerPart = (net::kMaxUnreliableSize - kBatchHeaderSize) / kEnemyStateSize; // 13
    inline constexpr size_t kMaxBatchEnemies = kStatesPerPart * kMaxBatchParts;
    static_assert(kStatesPerPart == 13);
    static_assert(kBatchHeaderSize + kStatesPerPart * kEnemyStateSize <= net::kMaxUnreliableSize);

    struct EnemyRoomBatch
    {
        uint8_t version = kBatchVersion;
        uint8_t part = 0;
        uint8_t partCount = 1;
        uint16_t room = kNoRoom;
        uint16_t rosterVersion = 0;
        uint32_t seq = 0;
        uint32_t timeMs = 0;
        uint32_t hitAck = 0;
        std::vector<EnemyState> states;
    };

    inline size_t EncodedSize(const EnemyRoomBatch& m) { return kBatchHeaderSize + m.states.size() * kEnemyStateSize; }
    inline void Write(Writer& w, const EnemyRoomBatch& m)
    {
        w.U8(m.version);
        w.U8(m.part);
        w.U8(m.partCount);
        w.U8(static_cast<uint8_t>(m.states.size()));
        w.U16(m.room);
        w.U16(m.rosterVersion);
        w.U32(m.seq);
        w.U32(m.timeMs);
        w.U32(m.hitAck);
        for (const auto& s : m.states)
            WriteEnemyState(w, s);
    }
    inline bool Read(Reader& r, EnemyRoomBatch& m)
    {
        m.version = r.U8();
        m.part = r.U8();
        m.partCount = r.U8();
        uint8_t count = r.U8();
        m.room = r.U16();
        m.rosterVersion = r.U16();
        m.seq = r.U32();
        m.timeMs = r.U32();
        m.hitAck = r.U32();
        if (!r.Ok() || m.version != kBatchVersion || m.partCount == 0 || m.partCount > kMaxBatchParts ||
            m.part >= m.partCount || count > kStatesPerPart || BadRoom(m.room) || r.Remaining() != count * kEnemyStateSize)
            return false;
        m.states.resize(count);
        for (auto& s : m.states)
            if (!ReadEnemyState(r, s, m.room))
                return false;
        return r.Ok();
    }

    // Splits one sample of a room into parts (states in the given order, 14 per part). An empty
    // room gives one empty part. Enemies past kMaxBatchEnemies are left out (counted in `dropped`).
    inline std::vector<EnemyRoomBatch> SplitBatch(const EnemyRoomBatch& whole, size_t* dropped = nullptr)
    {
        std::vector<EnemyRoomBatch> parts;
        size_t n = std::min(whole.states.size(), kMaxBatchEnemies);
        if (dropped != nullptr)
            *dropped = whole.states.size() - n;
        size_t count = n == 0 ? 1 : (n + kStatesPerPart - 1) / kStatesPerPart;
        for (size_t p = 0; p < count; p++)
        {
            EnemyRoomBatch b = whole;
            b.states.clear();
            b.part = static_cast<uint8_t>(p);
            b.partCount = static_cast<uint8_t>(count);
            size_t first = p * kStatesPerPart;
            size_t last = std::min(n, first + kStatesPerPart);
            b.states.assign(whole.states.begin() + static_cast<std::ptrdiff_t>(first),
                            whole.states.begin() + static_cast<std::ptrdiff_t>(last));
            parts.push_back(std::move(b));
        }
        return parts;
    }

    inline uint16_t BatchMessageType(uint8_t part) { return static_cast<uint16_t>(static_cast<uint16_t>(EnemyMessage::RoomBatch) + part); }

    // ---- EnemySpawnInfo (0x1C8, reliable) ---------------------------------------------------------

    // The owner's roster of a room: every enemy unit it has there (dead ones too: corpses stay),
    // with the values it rolled when the units were created (HP calcEnemyHP 0x4CA860, zombie
    // variant rng() % 3, pose). Sent when the other player enters the owner's room, when the set
    // of units changes while the other player is there, and on SpawnRequest. The non-owner
    // compares it with its own units (spawn mismatch).
    //
    // Wire layout (8 + 12n bytes):
    //   0x00 u16 room
    //   0x02 u16 version        +1 per roster sent for the room (EnemyRoomBatch::rosterVersion)
    //   0x04 u16 count n (<= kMaxBatchEnemies)
    //   0x06 u16 reserved
    //   0x08 n × { u16 slot; u8 childType; u8 childIndex; u8 type; u8 variant; u8 pose;
    //              u8 flags (bit 0 dead); i16 hp; u16 reserved }
    struct SpawnEntry
    {
        EnemyNetId id;
        uint8_t type = 0;
        uint8_t variant = 0;
        uint8_t pose = 0;
        bool dead = false;
        int16_t hp = 0;
        bool operator==(const SpawnEntry&) const = default;
    };

    struct EnemySpawnInfo
    {
        uint16_t room = kNoRoom;
        uint16_t version = 0;
        std::vector<SpawnEntry> entries;
    };
    inline constexpr size_t kSpawnEntrySize = 12;

    inline size_t EncodedSize(const EnemySpawnInfo& m) { return 8 + m.entries.size() * kSpawnEntrySize; }
    inline void Write(Writer& w, const EnemySpawnInfo& m)
    {
        w.U16(m.room);
        w.U16(m.version);
        w.U16(static_cast<uint16_t>(m.entries.size()));
        w.U16(0);
        for (const auto& e : m.entries)
        {
            WriteNetId(w, e.id);
            w.U8(e.type);
            w.U8(e.variant);
            w.U8(e.pose);
            w.U8(e.dead ? 1 : 0);
            w.U16(static_cast<uint16_t>(e.hp));
            w.U16(0);
        }
    }
    inline bool Read(Reader& r, EnemySpawnInfo& m)
    {
        m.room = r.U16();
        m.version = r.U16();
        uint16_t count = r.U16();
        r.U16();
        if (!r.Ok() || BadRoom(m.room) || count > kMaxBatchEnemies || r.Remaining() != count * kSpawnEntrySize)
            return false;
        m.entries.resize(count);
        for (auto& e : m.entries)
        {
            ReadNetId(r, e.id, m.room);
            e.type = r.U8();
            e.variant = r.U8();
            e.pose = r.U8();
            e.dead = (r.U8() & 1) != 0;
            e.hp = static_cast<int16_t>(r.U16());
            r.U16();
            if (!e.id.Valid())
                return false;
        }
        return r.Ok();
    }

    inline SpawnEntry SpawnEntryOf(const EnemyState& s)
    {
        return SpawnEntry{s.id, s.type, s.variant, s.pose, s.Dead(), s.hp};
    }

    // ---- EnemyHandoff (0x1C9, reliable) -----------------------------------------------------------

    // Sent by a room's owner when it stops owning the room (it left, or the host walked into the
    // guest's room): its last state of every enemy there, and the newest EnemyHit it applied. The
    // new owner writes the states into its units and restarts their actions (TakeoverAction).
    //
    // Wire layout (16 + 80n bytes):
    //   0x00 u16 room
    //   0x02 u16 count n (<= kMaxBatchEnemies)
    //   0x04 u32 seq            the sender's batch sequence at the hand-off
    //   0x08 u32 timeMs         the sender's clock
    //   0x0C u32 hitAck         newest EnemyHit seq applied from the receiver
    //   0x10 n × EnemyState
    struct EnemyHandoff
    {
        uint16_t room = kNoRoom;
        uint32_t seq = 0;
        uint32_t timeMs = 0;
        uint32_t hitAck = 0;
        std::vector<EnemyState> states;
    };

    inline size_t EncodedSize(const EnemyHandoff& m) { return 16 + m.states.size() * kEnemyStateSize; }
    inline void Write(Writer& w, const EnemyHandoff& m)
    {
        w.U16(m.room);
        w.U16(static_cast<uint16_t>(m.states.size()));
        w.U32(m.seq);
        w.U32(m.timeMs);
        w.U32(m.hitAck);
        for (const auto& s : m.states)
            WriteEnemyState(w, s);
    }
    inline bool Read(Reader& r, EnemyHandoff& m)
    {
        m.room = r.U16();
        uint16_t count = r.U16();
        m.seq = r.U32();
        m.timeMs = r.U32();
        m.hitAck = r.U32();
        if (!r.Ok() || BadRoom(m.room) || count > kMaxBatchEnemies || r.Remaining() != count * kEnemyStateSize)
            return false;
        m.states.resize(count);
        for (auto& s : m.states)
            if (!ReadEnemyState(r, s, m.room))
                return false;
        return r.Ok();
    }

    // ---- EnemyDied (0x1CA, reliable) --------------------------------------------------------------

    // An enemy of a room this PC owns died (life <= 0 or state & 8), seen at a sample. The puppet
    // copies routine/sub/attr/state/meshBits once and then runs its own death routines (Co-op,
    // "Death on a puppet"). `state.lastAttacker`/`lastWeapon` name the killer, so the shooter's PC
    // can count the kill (sGameInfo +0x12 counts only the controlled player's kills).
    //
    // Wire layout (88 bytes): 0x00 u16 room, 0x02 u16 reserved, 0x04 u32 seq (the owner's sample, as
    // EnemyRoomBatch.seq: protocol 9), 0x08 EnemyState. The receiver drops a death older than the
    // newest state it took for that enemy (review S10: a reliable death that arrives after the enemy
    // got back up must not put it back into dying).
    struct EnemyDied
    {
        EnemyState state;
        uint32_t seq = 0;
    };
    inline size_t EncodedSize(const EnemyDied&) { return 8 + kEnemyStateSize; }
    inline void Write(Writer& w, const EnemyDied& m)
    {
        w.U16(m.state.id.room);
        w.U16(0);
        w.U32(m.seq);
        WriteEnemyState(w, m.state);
    }
    inline bool Read(Reader& r, EnemyDied& m)
    {
        uint16_t room = r.U16();
        r.U16();
        m.seq = r.U32();
        return r.Ok() && !BadRoom(room) && ReadEnemyState(r, m.state, room);
    }

    // ---- EnemySpawnRequest (0x1CB, reliable) ------------------------------------------------------

    // The non-owner has states for a room but no (or an older) roster: send EnemySpawnInfo again.
    // Wire layout (4 bytes): 0x00 u16 room, 0x02 u16 reserved.
    struct EnemySpawnRequest
    {
        uint16_t room = kNoRoom;
    };
    inline size_t EncodedSize(const EnemySpawnRequest&) { return 4; }
    inline void Write(Writer& w, const EnemySpawnRequest& m)
    {
        w.U16(m.room);
        w.U16(0);
    }
    inline bool Read(Reader& r, EnemySpawnRequest& m)
    {
        m.room = r.U16();
        r.U16();
        return r.Ok() && !BadRoom(m.room);
    }

    // ---- EnemyRestart (0x1CE, reliable) -----------------------------------------------------------

    // Open items day (16 Dec 2026): the EnemySync on one PC is made anew while the other PC's goes on, on the same
    // connection (the guest's Quit to title and rejoin). The new one posts it before anything else (EnemySync::Begin);
    // the receiver forgets what it took from the sender's old one: the newest EnemyHit, PlayerHit / Grab and ShotFired
    // seqs, its hit ack, and each puppet's batch seq. Before it the host dropped the new guest's first hits on its
    // enemies, and its enemies' hits on the host, as duplicates. Wire layout (4 bytes): 0x00 u32 reserved.
    struct EnemyRestart
    {
    };
    inline size_t EncodedSize(const EnemyRestart&) { return 4; }
    inline void Write(Writer& w, const EnemyRestart&) { w.U32(0); }
    inline bool Read(Reader& r, EnemyRestart&)
    {
        r.U32();
        return r.Ok();
    }

    // ---- LeechPieces (0x1CC, unreliable) ---------------------------------------------------------

    // Marcus's leech form (type 0x43) is drawn as 18 leech pieces (0x45 children). Their places come
    // from a per-piece state machine in the parent (0x4A8CC0, run by the update after the routine):
    // states at +0x6F90 + i*4, flags at +0x6AB8 + i*4, matrices at +0x6B10 + i*0x40, which 0x4AE760
    // copies into the pieces. The states are set by routine code, which a puppet skips, so the owner
    // sends them. Sent at the batch rate for each owned 0x43 while the peer is in its room (on with
    // role=; leech_sync=0 turns it off). Co-op M6e and M7.
    //
    // Wire layout (8 + 56n bytes):
    //   0x00 u16  room
    //   0x02 u16  slot          the Marcus's arrange slot (EnemyNetId, not a child)
    //   0x04 u8   count         n (1..18)
    //   0x05 u8   reserved
    //   0x06 u16  ownerMs       the owner's clock when sent (low 16 bits; M12): played back on the
    //                           EnemyState's clock, interpDelayMs behind (enemy::DelayedLatest)
    //   0x08 n × { u32 state (+0x6F90), u32 flags (+0x6AB8), f32 m[12] (+0x6B10: rows 0..3, x y z) }
    inline constexpr size_t kLeechPieces = 18;
    inline constexpr size_t kLeechPieceSize = 56;
    inline constexpr uint32_t kLeechPieceMaxState = 31; // 0x4A8CC0 switches on 0..7; above is bad input
    static_assert(8 + kLeechPieces * kLeechPieceSize <= net::kMaxUnreliableSize);

    struct LeechPiece
    {
        uint32_t state = 0;
        uint32_t flags = 0;
        float m[12] = {};
        bool operator==(const LeechPiece&) const = default;
    };
    struct LeechPieces
    {
        uint16_t room = kNoRoom;
        uint16_t slot = kNoSlot;
        std::vector<LeechPiece> pieces;
        uint16_t ownerMs = 0;
    };
    inline size_t EncodedSize(const LeechPieces& m) { return 8 + m.pieces.size() * kLeechPieceSize; }
    inline void Write(Writer& w, const LeechPieces& m)
    {
        w.U16(m.room);
        w.U16(m.slot);
        w.U8(static_cast<uint8_t>(m.pieces.size()));
        w.U8(0);
        w.U16(m.ownerMs);
        for (const auto& p : m.pieces)
        {
            w.U32(p.state);
            w.U32(p.flags);
            for (float f : p.m)
                WriteF32(w, f);
        }
    }
    // False if short, the count is 0 or over 18, a state is out of range or a float is not finite.
    inline bool Read(Reader& r, LeechPieces& m)
    {
        m.room = r.U16();
        m.slot = r.U16();
        uint8_t n = r.U8();
        r.U8();
        m.ownerMs = r.U16();
        if (!r.Ok() || BadRoom(m.room) || m.slot >= kArrangeSlots || n == 0 || n > kLeechPieces ||
            r.Remaining() < n * kLeechPieceSize)
            return false;
        m.pieces.resize(n);
        for (auto& p : m.pieces)
        {
            p.state = r.U32();
            p.flags = r.U32();
            for (float& f : p.m)
                f = ReadF32(r);
            if (!r.Ok() || p.state > kLeechPieceMaxState || !Finite(p.m, std::size(p.m)))
                return false;
        }
        return r.Ok();
    }

    // ---- BossState (0x1CD, unreliable) -----------------------------------------------------------

    // A boss whose update doesn't go through the five routine thunks keeps state the EnemyState
    // doesn't carry. The Queen Leech (type 0x47, update 0x4C21E0) runs its AI inside its update and
    // keeps its phase in its own words: words[0] = flags +0x6A18 (0x40: the sunlight phase, where
    // hits only add to +0x6A5C), words[1] = motion index +0x6A24 (its sounds by frame, 0x4C1670),
    // words[2] = its target (+0x6A1C) as a character (kRebecca, kBilly, kNoCharacter). Sent at the
    // batch rate for each owned boss while the peer is in its room (Co-op M10).
    //
    // Wire layout (8 + 4n bytes):
    //   0x00 u16  room
    //   0x02 u16  slot          the boss's arrange slot
    //   0x04 u8   type          chara type (0x47)
    //   0x05 u8   count         n (1..8)
    //   0x06 u16  ownerMs       the owner's clock when sent (low 16 bits; M12), as in LeechPieces
    //   0x08 n × u32 words
    inline constexpr size_t kBossWords = 8;

    struct BossState
    {
        uint16_t room = kNoRoom;
        uint16_t slot = kNoSlot;
        uint8_t type = 0;
        std::vector<uint32_t> words;
        uint16_t ownerMs = 0;
    };
    inline size_t EncodedSize(const BossState& m) { return 8 + m.words.size() * 4; }
    inline void Write(Writer& w, const BossState& m)
    {
        w.U16(m.room);
        w.U16(m.slot);
        w.U8(m.type);
        w.U8(static_cast<uint8_t>(m.words.size()));
        w.U16(m.ownerMs);
        for (uint32_t v : m.words)
            w.U32(v);
    }
    // False if short, the room or slot is bad, or the count is 0 or over 8.
    inline bool Read(Reader& r, BossState& m)
    {
        m.room = r.U16();
        m.slot = r.U16();
        m.type = r.U8();
        uint8_t n = r.U8();
        m.ownerMs = r.U16();
        if (!r.Ok() || BadRoom(m.room) || m.slot >= kArrangeSlots || n == 0 || n > kBossWords || r.Remaining() < n * 4u)
            return false;
        m.words.resize(n);
        for (auto& v : m.words)
            v = r.U32();
        return r.Ok();
    }

    // ---- Encode / decode --------------------------------------------------------------------------

    template <class T>
    std::vector<uint8_t> Encode(const T& m)
    {
        std::vector<uint8_t> out(EncodedSize(m));
        Writer w(out.data(), out.size());
        Write(w, m);
        out.resize(w.Size());
        return out;
    }

    // Decodes a whole payload: fails on a short payload, trailing bytes or bad values.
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
    void Post(Outbox& out, uint16_t type, const T& m)
    {
        out.push_back(OutMessage{type, Encode(m)});
    }
    template <class T>
    void Post(Outbox& out, EnemyMessage type, const T& m)
    {
        Post(out, static_cast<uint16_t>(type), m);
    }
}
