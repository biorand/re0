#pragma once

// Co-op game messages (pure, no Windows dependency; tested by coop_game_test). They travel as
// game messages of the transport (type >= net::kFirstGameMessage), written field by field with the
// little-endian Writer/Reader of net_format.h. The wiki page Co-op-Network documents the layout.

#include "net_format.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace enhanced::coop::game
{
    // Game message types.
    inline constexpr uint16_t kMsgPlayerState = net::kFirstGameMessage + 0; // unreliable, ~30 Hz

    // ---- Ranges of game values from the other PC (review finding 3) --------------------------------
    // Checked right before a value reaches a game function; out of range, that one call is skipped and
    // logged. Jan 28 2025 build; the wiki (Co-op, Item IDs, Executable) has the sources.

    // Weapon ids (unit +0x6950, equipWeapon 0x50D870): the weapon item ids 0..24, which WeaponDataTable
    // (0xD90B38, 0x20 bytes per id 0..0x18) covers.
    inline constexpr uint32_t kMaxWeaponId = 24;
    inline bool ValidWeapon(uint32_t weapon) { return weapon <= kMaxWeaponId; }

    // Packed motions (bank << 8) | index: a unit has 16 motion banks (rMotionList* at +0xEF4); 0xFFFF is
    // none. The game itself refuses a bank that isn't loaded (0x73E650); its script op anim_settype2
    // (0x579A90) also wants the index below the bank's motion count, u16 at [[bank] + 0x68] + 6. The
    // glue reads that count (MotionPlayable).
    inline constexpr uint16_t kNoMotion = 0xFFFF;
    inline constexpr uint32_t kMotionBanks = 16;
    inline bool MotionShapeOk(uint16_t packed) { return packed != kNoMotion && static_cast<uint32_t>(packed >> 8) < kMotionBanks; }
    inline uint32_t MotionBank(uint16_t packed) { return (packed >> 8) & 0xF; }
    inline bool MotionInBank(uint16_t packed, uint32_t bankCount) { return static_cast<uint32_t>(packed & 0xFF) < bankCount; }

    // A zombie's variant (+0x6AB0), rolled 0..2 at its first spawn.
    inline bool ValidZombieVariant(uint8_t variant) { return variant <= 2; }

    // A giant spider's surface (+0x6AE8: floor, wall, ceiling), sent in the zombie variant's byte.
    inline bool ValidSpiderSurface(uint8_t surface) { return surface <= 2; }

    // A motion speed (unit +0x1004, uCharaBase::animSetSpeed 0x521B90): the AIs use 0 (hold the pose) and 1;
    // the scripts' anim_speed ops go a little past it. Negative or huge would run a motion backwards or skip it.
    inline constexpr float kMaxMotionSpeed = 8.0f;
    inline bool ValidMotionSpeed(float speed) { return speed >= 0.0f && speed <= kMaxMotionSpeed; }

    inline constexpr uint8_t kPlayerStateVersion = 5; // 5: outfit id and map floor
    inline constexpr uint8_t kUnknownCostume = 0xFF;
    inline constexpr uint8_t kUnknownMapFloor = 0xFF;

    // PlayerState flags.
    inline constexpr uint16_t kStatePlayable = 0x0001; // the sender's room is playable (cRoomPhaseMain)
    inline constexpr uint16_t kStateAiming = 0x0002;   // think state 1 (weapon)
    inline constexpr uint16_t kStateDamage = 0x0004;   // think state 2 (hit reaction, grab)
    inline constexpr uint16_t kStateDying = 0x0008;    // think state 3, or HP <= 0
    inline constexpr uint16_t kStatePoisoned = 0x0010; // status bit 0x1
    inline constexpr uint16_t kStateSpectating = 0x0020; // M6: the sender's character is out of play (it
                                                          // watches ours); don't drive the puppet from it
    inline constexpr uint16_t kStatePadInput = 0x0040;   // the sender plays on a gamepad (sGamePad +0xBCD): its
                                                          // struggles weigh more (uEnemyBase::getLeverCheckConutBias)
    inline constexpr uint16_t kStateFrozen = 0x0080;     // the sender's characters don't move this frame (a pause mode
                                                          // stops sGameUnit's chara line 9: a menu, a message, a door,
                                                          // the pause menu): a spectator there stops its own (spectate.h)
    inline constexpr uint16_t kStateDoor = 0x0100;       // the sender is in a door transition (sDoorLoad, room phase
                                                          // 4) to doorRoom: its puppet fades out, a spectator follows
    inline constexpr uint16_t kStateSwapWant = 0x0200;   // the sender held the switch-character button for 2 s: it asks
                                                          // to swap characters (swap.h); the other PC shows it
    inline constexpr uint16_t kStateAway = 0x0400;       // with kStateSpectating: the sender is away (spectate.h Away, 17 Dec
                                                          // 2026): its own character waits where it left it (parked there on
                                                          // its PC), not the AI's to run; this PC keeps it parked and hidden

    // The sender's own character, sent unreliably about 30 times a second.
    //
    // Wire layout (93 bytes):
    //   0x00 u8   version       kPlayerStateVersion
    //   0x01 u8   character     1 Rebecca, 2 Billy (playerChange numbers), 0 unknown
    //   0x02 u16  flags         kState*
    //   0x04 u32  frame         the sender's frame counter (playable frames)
    //   0x08 u32  timeMs        the sender's clock in ms (any origin; only differences count)
    //   0x0C i32  room          scene room (SceneInfo +0x0C: stage << 8 | room, after bgchange), -1 none
    //   0x10 i32  cameraCut     SceneInfo +0x10
    //   0x14 f32  pos[3]        unit +0x40
    //   0x20 f32  yaw           radians, 2 * atan2(qy, qw) of unit +0x50
    //   0x24 u16  motion0       layer 0 packed motion (bank << 8 | index), unit +0x4A4; 0xFFFF none
    //   0x26 u16  motion1       layer 1 packed motion, unit +0x5E4
    //   0x28 f32  frame0        layer 0 frame, unit +0x4EC
    //   0x2C f32  frame1        layer 1 frame, unit +0x62C
    //   0x30 f32  speed0        layer 0 speed, unit +0x4FC
    //   0x34 u32  weapon        equipped weapon item id, unit +0x6950
    //   0x38 i16  hp            unit +0x1030
    //   0x3A i16  maxHp         150 Rebecca, 250 Billy
    //   0x3C u32  status        unit +0x68C4 (0x1 poison, 0x4000 invincible)
    //   0x40 u8   condition     unit +0x68BC (0 Fine, 1 Caution, 2 Danger)
    //   0x41 u8   thinkState    think +0x08 (0 move, 1 weapon, 2 damage, 3 death)
    //   0x42 u8   thinkSub      think +0x0C
    //   0x43 u8   aimDir        unit +0x6954
    //   0x44 i32  listRoom      SceneInfo +0x08: the base room, the sArrange room list the character's
    //                           node belongs in (tr06 = 6 while room is its variant tr1e = 0x1E); -1 none
    //   0x48 f32  origin[3]     SceneInfo +0x20: the room's origin (arrange records are relative to it)
    //   0x54 u16  struggles     frames the sender struggled in a damage state (think +0x34), counting up
    //                           and wrapping: the room owner's enemies that hold the sender's puppet read
    //                           them as its struggles (puppet_struggle.h)
    //   0x56 i16  doorRoom      kStateDoor: the room the door goes to (sDoorLoad +0x20, a base room), else -1
    //   0x58 u8   doorEntry     its entry (+0x24)
    //   0x59 u8   doorModel     the door model (+0x34) as the door started, before door skip made it 0
    //   0x5A u8   doorDir       its direction (+0x38)
    //   0x5B u8   costume       character's selected costume id, 0xFF unknown
    //   0x5C u8   mapFloor      the map floor of the sender's camera cut, 0xFF unknown
    struct PlayerState
    {
        uint8_t version = kPlayerStateVersion;
        uint8_t character = 0;
        uint16_t flags = 0;
        uint32_t frame = 0;
        uint32_t timeMs = 0;
        int32_t room = -1;
        int32_t cameraCut = -1;
        float pos[3] = {};
        float yaw = 0;
        uint16_t motion0 = 0xFFFF;
        uint16_t motion1 = 0xFFFF;
        float frame0 = 0;
        float frame1 = 0;
        float speed0 = 0;
        uint32_t weapon = 0;
        int16_t hp = 0;
        int16_t maxHp = 0;
        uint32_t status = 0;
        uint8_t condition = 0;
        uint8_t thinkState = 0;
        uint8_t thinkSub = 0;
        uint8_t aimDir = 0;
        int32_t listRoom = -1;
        float origin[3] = {};
        uint16_t struggles = 0;
        int16_t doorRoom = -1;
        uint8_t doorEntry = 0;
        uint8_t doorModel = 0;
        uint8_t doorDir = 0;
        uint8_t costume = kUnknownCostume;
        uint8_t mapFloor = kUnknownMapFloor;
    };
    inline constexpr size_t kPlayerStateSize = 93;

    inline uint32_t FloatBits(float f)
    {
        uint32_t u;
        std::memcpy(&u, &f, sizeof(u));
        return u;
    }
    inline float BitsFloat(uint32_t u)
    {
        float f;
        std::memcpy(&f, &u, sizeof(f));
        return f;
    }

    inline void WritePlayerState(net::Writer& w, const PlayerState& s)
    {
        w.U8(s.version);
        w.U8(s.character);
        w.U16(s.flags);
        w.U32(s.frame);
        w.U32(s.timeMs);
        w.U32(static_cast<uint32_t>(s.room));
        w.U32(static_cast<uint32_t>(s.cameraCut));
        for (float p : s.pos)
            w.U32(FloatBits(p));
        w.U32(FloatBits(s.yaw));
        w.U16(s.motion0);
        w.U16(s.motion1);
        w.U32(FloatBits(s.frame0));
        w.U32(FloatBits(s.frame1));
        w.U32(FloatBits(s.speed0));
        w.U32(s.weapon);
        w.U16(static_cast<uint16_t>(s.hp));
        w.U16(static_cast<uint16_t>(s.maxHp));
        w.U32(s.status);
        w.U8(s.condition);
        w.U8(s.thinkState);
        w.U8(s.thinkSub);
        w.U8(s.aimDir);
        w.U32(static_cast<uint32_t>(s.listRoom));
        for (float o : s.origin)
            w.U32(FloatBits(o));
        w.U16(s.struggles);
        w.U16(static_cast<uint16_t>(s.doorRoom));
        w.U8(s.doorEntry);
        w.U8(s.doorModel);
        w.U8(s.doorDir);
        w.U8(s.costume);
        w.U8(s.mapFloor);
    }

    // False for a short or newer-version message, or a non-finite position (a bad packet must
    // never put NaN into a game unit).
    inline bool ReadPlayerState(net::Reader& r, PlayerState& s)
    {
        s.version = r.U8();
        s.character = r.U8();
        s.flags = r.U16();
        s.frame = r.U32();
        s.timeMs = r.U32();
        s.room = static_cast<int32_t>(r.U32());
        s.cameraCut = static_cast<int32_t>(r.U32());
        for (float& p : s.pos)
            p = BitsFloat(r.U32());
        s.yaw = BitsFloat(r.U32());
        s.motion0 = r.U16();
        s.motion1 = r.U16();
        s.frame0 = BitsFloat(r.U32());
        s.frame1 = BitsFloat(r.U32());
        s.speed0 = BitsFloat(r.U32());
        s.weapon = r.U32();
        s.hp = static_cast<int16_t>(r.U16());
        s.maxHp = static_cast<int16_t>(r.U16());
        s.status = r.U32();
        s.condition = r.U8();
        s.thinkState = r.U8();
        s.thinkSub = r.U8();
        s.aimDir = r.U8();
        s.listRoom = static_cast<int32_t>(r.U32());
        for (float& o : s.origin)
            o = BitsFloat(r.U32());
        s.struggles = r.U16();
        s.doorRoom = static_cast<int16_t>(r.U16());
        s.doorEntry = r.U8();
        s.doorModel = r.U8();
        s.doorDir = r.U8();
        s.costume = r.U8();
        s.mapFloor = r.U8();
        if (!r.Ok() || s.version != kPlayerStateVersion)
            return false;
        for (float f : {s.pos[0], s.pos[1], s.pos[2], s.yaw, s.frame0, s.frame1, s.speed0, s.origin[0], s.origin[1], s.origin[2]})
            if (!std::isfinite(f))
                return false;
        return true;
    }

    inline size_t EncodePlayerState(const PlayerState& s, uint8_t* out, size_t capacity)
    {
        net::Writer w(out, capacity);
        WritePlayerState(w, s);
        return w.Ok() ? w.Size() : 0;
    }

    inline bool DecodePlayerState(const uint8_t* data, size_t size, PlayerState& s)
    {
        net::Reader r(data, size);
        return ReadPlayerState(r, s);
    }

    // ---- Interpolation ------------------------------------------------------------------------

    inline constexpr float kPi = 3.14159265358979f;

    // a + (b - a) * t along the shorter way round the circle.
    inline float LerpAngle(float a, float b, float t)
    {
        float d = std::fmod(b - a, 2 * kPi);
        if (d > kPi)
            d -= 2 * kPi;
        else if (d < -kPi)
            d += 2 * kPi;
        return a + d * t;
    }

    // Remote states in arrival order, played back `delayMs` behind the sender's clock. The clock
    // offset (local - remote) is the smallest one seen recently, so jitter only ever adds delay.
    class StateBuffer
    {
    public:
        static constexpr int kCapacity = 32;

        void Reset()
        {
            m_count = 0;
            m_haveOffset = false;
        }

        // A state received at local time nowMs. Old or duplicate frames are dropped (false).
        bool Push(const PlayerState& s, uint32_t nowMs)
        {
            if (m_count > 0)
            {
                const PlayerState& last = At(m_count - 1);
                if (static_cast<int32_t>(s.timeMs - last.timeMs) <= 0)
                    return false;
            }
            int32_t offset = static_cast<int32_t>(nowMs - s.timeMs);
            // Let the offset grow back slowly (1 ms per later state, never past what was seen) so a
            // clock that drifts is followed.
            if (!m_haveOffset || offset < m_offset)
                m_offset = offset;
            else if (offset > m_offset)
                m_offset++;
            m_haveOffset = true;
            if (m_count == kCapacity)
            {
                m_head = (m_head + 1) % kCapacity;
                m_count--;
            }
            m_states[(m_head + m_count) % kCapacity] = s;
            m_count++;
            return true;
        }

        int Count() const { return m_count; }
        const PlayerState& Latest() const { return At(m_count - 1); }

        // Layer 0's speed as the newest states' frames show it (frames a second / 30, the unit of speed0), when they
        // play one motion forward over at least minSpanMs (no wrap, no other motion, no gap over maxSpanMs); -1
        // otherwise. For a motion whose frames a think or the loader drives (the pl18 valve turn: speed0 2, the frames
        // 10 a second), speed0 says nothing.
        float MeasuredLayerSpeed(uint32_t minSpanMs = 150, uint32_t maxSpanMs = 600) const
        {
            if (m_count < 2)
                return -1.0f;
            const PlayerState& n = At(m_count - 1);
            for (int i = m_count - 2; i >= 0; i--)
            {
                const PlayerState& o = At(i);
                const PlayerState& next = At(i + 1);
                if (o.motion0 != n.motion0 || o.room != n.room || o.frame0 > next.frame0)
                    return -1.0f;
                uint32_t span = n.timeMs - o.timeMs;
                if (span > maxSpanMs)
                    return -1.0f;
                if (span >= minSpanMs)
                    return (n.frame0 - o.frame0) * 1000.0f / static_cast<float>(span) / 30.0f;
            }
            return -1.0f;
        }

        // The state to show at local time nowMs: interpolated between the two states around
        // (now - offset - delay) when both are in the same room, else the nearest older one. False
        // when empty.
        bool Sample(uint32_t nowMs, uint32_t delayMs, PlayerState& out) const
        {
            if (m_count == 0)
                return false;
            uint32_t t = nowMs - static_cast<uint32_t>(m_offset) - delayMs;
            // Newest state at or before t.
            int i = m_count - 1;
            while (i > 0 && static_cast<int32_t>(At(i).timeMs - t) > 0)
                i--;
            const PlayerState& a = At(i);
            out = a;
            if (static_cast<int32_t>(a.timeMs - t) > 0 || i == m_count - 1)
                return true; // before the oldest, or past the newest: hold
            const PlayerState& b = At(i + 1);
            if (a.room != b.room)
                return true;
            float f = static_cast<float>(t - a.timeMs) / static_cast<float>(b.timeMs - a.timeMs);
            for (int k = 0; k < 3; k++)
                out.pos[k] = a.pos[k] + (b.pos[k] - a.pos[k]) * f;
            out.yaw = LerpAngle(a.yaw, b.yaw, f);
            if (a.motion0 == b.motion0 && b.frame0 >= a.frame0)
                out.frame0 = a.frame0 + (b.frame0 - a.frame0) * f;
            return true;
        }

    private:
        const PlayerState& At(int i) const { return m_states[(m_head + i) % kCapacity]; }

        PlayerState m_states[kCapacity];
        int m_head = 0;
        int m_count = 0;
        int32_t m_offset = 0;
        bool m_haveOffset = false;
    };

    // Frames between two motion frames of a looping motion of length `length` (lastFrame + 1),
    // the short way round. Used to decide when the puppet's frame drifted too far. A motion that
    // loops from `loopStart` (Rebecca's idle: 90..200) wraps from its last frame to loopStart, so
    // two frames in the loop are that much shorter apart (16 Dec 2026: 199 and 90 were 92 apart,
    // and the puppet was pulled back once each loop).
    inline float FrameDistance(float a, float b, float length, float loopStart = 0)
    {
        float d = std::fabs(a - b);
        float span = length;
        if (loopStart > 0 && loopStart < length && a >= loopStart && b >= loopStart)
            span = length - loopStart;
        if (span > 1 && d > span / 2)
            d = span - d;
        return d;
    }

    // The speed a puppet's motion control gets for the other player's layer-0 speed (PlayerState
    // speed0, unit +0x4FC = the control's speed times the scale), or a negative value when there is
    // nothing to set: an unusable speed, or the puppet's layer 0 already within 0.01 of it.
    // The layer speed a puppet should play the other player's motion at: its speed0, unless its frames say otherwise
    // (measured, from StateBuffer::MeasuredLayerSpeed; -1 unknown) by more than a third of a layer speed unit.
    inline float PuppetLayerSpeed(float speed0, float measured)
    {
        if (measured >= 0.0f && std::fabs(measured - speed0) > 0.33f)
            return measured;
        return speed0;
    }

    inline float PuppetControlSpeed(float remoteLayerSpeed, float puppetLayerSpeed, float scale)
    {
        if (!(remoteLayerSpeed >= 0.0f && remoteLayerSpeed <= 16.0f) || !(scale > 0.0f))
            return -1.0f;
        if (std::fabs(remoteLayerSpeed - puppetLayerSpeed) <= 0.01f)
            return -1.0f;
        return remoteLayerSpeed / scale;
    }
}
