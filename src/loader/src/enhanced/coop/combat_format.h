#pragma once

// Co-op combat: wire format (issue #139, milestone M5). Pure C++, ids 0x1D0..0x1DF (inside the
// enemy range 0x1C0..0x1FF of enemy_format.h). All reliable. Offsets are wire offsets; the wiki
// page Co-op-Network ("Enemy and combat sync (design)") documents the same layout and Co-op
// ("Puppet weapons (static)", "Enemies (static)") the game calls (Jan 28 2025 build).

#include "enemy_format.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace enhanced::coop::combat
{
    using enemy::EnemyNetId;
    using enemy::ReadF32;
    using enemy::ReadNetId;
    using enemy::WriteF32;
    using enemy::WriteNetId;
    using net::Reader;
    using net::Writer;

    enum class CombatMessage : uint16_t
    {
        ShotFired = 0x1D0, // shooter -> other PC: cosmetic replay on its puppet
        EnemyHit = 0x1D1,  // a player's hit on an enemy -> the enemy's room owner
        PlayerHit = 0x1D2, // room owner -> the PC of the player an enemy hit
        Grab = 0x1D3,      // room owner -> the PC of the grabbed player
        PlayerDied = 0x1D4,
        GameOver = 0x1D5,
        HitEffect = 0x1D6,   // room owner -> other PC: an enemy's hit effect to replay on its puppet
        EffectSpawn = 0x1D7, // room owner -> other PC: a one-shot effect an enemy's routine spawned, to replay on its puppet
        // 0x1D8..0x1DF reserved.
    };

    // ---- ShotFired (0x1D0) ------------------------------------------------------------------------

    enum class ShotKind : uint8_t
    {
        Fire = 1,   // think (1, 5): the weapon state machine fires (any category; melee swings too)
        Reload = 2, // think (1, 6)
    };

    // A shot or reload of the sender's own character. The receiver plays it on its puppet with
    // changeState 0x4FB2A0(think, 1, 5 | 6, 0) and drops the puppet's hits (Co-op, "Puppet weapons
    // (static)"). `counter` is +1 per event of the character, so the receiver replays exactly the
    // events it hasn't seen (ShotCounter).
    //
    // Wire layout (36 bytes):
    //   0x00 u8   character     1 Rebecca, 2 Billy
    //   0x01 u8   kind          ShotKind
    //   0x02 u8   aimDir        +0x6954 (0 level, 1 up, 2 down)
    //   0x03 u8   reserved
    //   0x04 u16  counter       +1 per ShotFired of this character
    //   0x06 u16  room
    //   0x08 u32  weapon        +0x6950
    //   0x0C f32  aimAngle      vertical aim angle 0x50F750 (radians)
    //   0x10 f32  pos[3]        shooter +0x40
    //   0x1C f32  yaw
    //   0x20 u32  timeMs        shooter's clock
    struct ShotFired
    {
        uint8_t character = 0;
        ShotKind kind = ShotKind::Fire;
        uint8_t aimDir = 0;
        uint16_t counter = 0;
        uint16_t room = enemy::kNoRoom;
        uint32_t weapon = 0;
        float aimAngle = 0;
        float pos[3] = {};
        float yaw = 0;
        uint32_t timeMs = 0;
    };
    inline size_t EncodedSize(const ShotFired&) { return 36; }
    inline void Write(Writer& w, const ShotFired& m)
    {
        w.U8(m.character);
        w.U8(static_cast<uint8_t>(m.kind));
        w.U8(m.aimDir);
        w.U8(0);
        w.U16(m.counter);
        w.U16(m.room);
        w.U32(m.weapon);
        WriteF32(w, m.aimAngle);
        for (float p : m.pos)
            WriteF32(w, p);
        WriteF32(w, m.yaw);
        w.U32(m.timeMs);
    }
    inline bool Read(Reader& r, ShotFired& m)
    {
        m.character = r.U8();
        uint8_t kind = r.U8();
        m.kind = static_cast<ShotKind>(kind);
        m.aimDir = r.U8();
        r.U8();
        m.counter = r.U16();
        m.room = r.U16();
        m.weapon = r.U32();
        m.aimAngle = ReadF32(r);
        for (float& p : m.pos)
            p = ReadF32(r);
        m.yaw = ReadF32(r);
        m.timeMs = r.U32();
        const float f[] = {m.aimAngle, m.pos[0], m.pos[1], m.pos[2], m.yaw};
        return r.Ok() && (kind == 1 || kind == 2) && m.aimDir <= 2 && (m.character == enemy::kRebecca || m.character == enemy::kBilly) &&
               enemy::Finite(f, 5);
    }

    // ---- EnemyHit (0x1D1) -------------------------------------------------------------------------

    enum class HitSource : uint8_t
    {
        Shot = 0,       // hit-scan 0x52F520 / 0x52FD10 / 0x530A50 -> sWeapon::hit 0x5313B0
        Melee = 1,      // knife 0x52EF90 (calls the target's +0x88)
        Projectile = 2, // a chara 0x72 unit; the shooter from getShooter 0x533900 (+0x67B4)
        Other = 3,
    };

    // A player's hit on an enemy, caught at the enemy's damage entry (vtable +0x8C) on a PC that
    // doesn't own the enemy's room: dropped there and sent to the owner, which rebuilds the
    // 0x18-byte HitInfo with attacker = its puppet of the shooter and calls +0x8C. Damage, crits
    // (RNG), reactions and death then happen on the owner only.
    //
    // Wire layout (60 bytes):
    //   0x00 u32  seq           sender's hit sequence (+1 per EnemyHit, from 1); the owner acks
    //                           it in EnemyRoomBatch/EnemyHandoff::hitAck and drops repeats
    //   0x04 u8   attacker      character (1 Rebecca, 2 Billy)
    //   0x05 u8   source        HitSource
    //   0x06 u16  room
    //   0x08 u16  slot          target net id
    //   0x0A u8   childType
    //   0x0B u8   childIndex
    //   0x0C i32  level         HitInfo +0x00 (0..3 distance band)
    //   0x10 u32  weapon        HitInfo +0x04
    //   0x14 u32  extra1        HitInfo +0x08 (weapon 0x1B only)
    //   0x18 u32  extra2        HitInfo +0x0C
    //   0x1C u16  hitPart       part the shooter's PC computed (zombie +0x6A8C), informational
    //   0x1E u16  reserved
    //   0x20 f32  hitPos[3]     hit position minus the enemy's pos on the shooter's PC
    //   0x2C f32  attackerPos[3]
    //   0x38 f32  attackerYaw
    struct EnemyHit
    {
        uint32_t seq = 0;
        uint8_t attacker = 0;
        HitSource source = HitSource::Shot;
        EnemyNetId target;
        int32_t level = 0;
        uint32_t weapon = 0;
        uint32_t extra1 = 0;
        uint32_t extra2 = 0;
        uint16_t hitPart = 0;
        float hitPos[3] = {};
        float attackerPos[3] = {};
        float attackerYaw = 0;
    };
    inline size_t EncodedSize(const EnemyHit&) { return 60; }
    inline void Write(Writer& w, const EnemyHit& m)
    {
        w.U32(m.seq);
        w.U8(m.attacker);
        w.U8(static_cast<uint8_t>(m.source));
        w.U16(m.target.room);
        WriteNetId(w, m.target);
        w.U32(static_cast<uint32_t>(m.level));
        w.U32(m.weapon);
        w.U32(m.extra1);
        w.U32(m.extra2);
        w.U16(m.hitPart);
        w.U16(0);
        for (float p : m.hitPos)
            WriteF32(w, p);
        for (float p : m.attackerPos)
            WriteF32(w, p);
        WriteF32(w, m.attackerYaw);
    }
    inline bool Read(Reader& r, EnemyHit& m)
    {
        m.seq = r.U32();
        m.attacker = r.U8();
        uint8_t source = r.U8();
        m.source = static_cast<HitSource>(source);
        uint16_t room = r.U16();
        ReadNetId(r, m.target, room);
        m.level = static_cast<int32_t>(r.U32());
        m.weapon = r.U32();
        m.extra1 = r.U32();
        m.extra2 = r.U32();
        m.hitPart = r.U16();
        r.U16();
        for (float& p : m.hitPos)
            p = ReadF32(r);
        for (float& p : m.attackerPos)
            p = ReadF32(r);
        m.attackerYaw = ReadF32(r);
        const float f[] = {m.hitPos[0], m.hitPos[1], m.hitPos[2], m.attackerPos[0], m.attackerPos[1], m.attackerPos[2], m.attackerYaw};
        return r.Ok() && m.seq != 0 && source <= 3 && !enemy::BadRoom(room) && m.target.Valid() && enemy::Finite(f, 7);
    }

    // ---- PlayerHit (0x1D2) ------------------------------------------------------------------------

    // An enemy's attack on the other player's character, caught on the room owner at the puppet's
    // vtable +0x88 (uPlayerBase::damage 0x512570, `u32 __thiscall(player, uUnit* attacker,
    // vec4* hitPos, u32 group, u32 index, uUnit* attacker2)`) and dropped there. The target's PC
    // calls +0x88 on its own unit with its puppet of the enemy as attacker.
    //
    // Wire layout (56 bytes):
    //   0x00 u32  seq           sender's sequence (+1 per PlayerHit/Grab, from 1)
    //   0x04 u8   target        character hit (1 Rebecca, 2 Billy)
    //   0x05 u8   enemyType     chara type of the attacker
    //   0x06 u16  room
    //   0x08 u16  slot, u8 childType, u8 childIndex   attacker's net id
    //   0x0C f32  hitPos[4]     the vec4 passed to 0x512570
    //   0x1C u32  group         0x512570 arg 3
    //   0x20 u32  index         0x512570 arg 4
    //   0x24 f32  enemyPos[3]   attacker's pos on the owner
    //   0x30 f32  enemyYaw
    //   0x34 u32  reserved
    struct PlayerHit
    {
        uint32_t seq = 0;
        uint8_t target = 0;
        uint8_t enemyType = 0;
        EnemyNetId enemy;
        float hitPos[4] = {};
        uint32_t group = 0;
        uint32_t index = 0;
        float enemyPos[3] = {};
        float enemyYaw = 0;
    };
    inline size_t EncodedSize(const PlayerHit&) { return 56; }
    inline void Write(Writer& w, const PlayerHit& m)
    {
        w.U32(m.seq);
        w.U8(m.target);
        w.U8(m.enemyType);
        w.U16(m.enemy.room);
        WriteNetId(w, m.enemy);
        for (float p : m.hitPos)
            WriteF32(w, p);
        w.U32(m.group);
        w.U32(m.index);
        for (float p : m.enemyPos)
            WriteF32(w, p);
        WriteF32(w, m.enemyYaw);
        w.U32(0);
    }
    inline bool Read(Reader& r, PlayerHit& m)
    {
        m.seq = r.U32();
        m.target = r.U8();
        m.enemyType = r.U8();
        uint16_t room = r.U16();
        ReadNetId(r, m.enemy, room);
        for (float& p : m.hitPos)
            p = ReadF32(r);
        m.group = r.U32();
        m.index = r.U32();
        for (float& p : m.enemyPos)
            p = ReadF32(r);
        m.enemyYaw = ReadF32(r);
        r.U32();
        const float f[] = {m.hitPos[0], m.hitPos[1], m.hitPos[2], m.hitPos[3], m.enemyPos[0], m.enemyPos[1], m.enemyPos[2], m.enemyYaw};
        return r.Ok() && m.seq != 0 && (m.target == enemy::kRebecca || m.target == enemy::kBilly) && enemy::Finite(f, 8);
    }

    // ---- Grab (0x1D3) -----------------------------------------------------------------------------

    // The owner's enemy wrote grabPhase (0x517340, `__thiscall(player, u32)`) on the puppet, or
    // took life from it with setLife during a grab, or pulled it (the Lurker reels in a swallowed
    // player: uEnemy30::pull): the target's PC does the same to its own unit (Co-op "Enemy → player",
    // option (a): one owner per enemy). Same sequence as PlayerHit.
    //
    // Wire layout (20 bytes):
    //   0x00 u32 seq
    //   0x04 u8  target         character
    //   0x05 u8  enemyType
    //   0x06 u16 room
    //   0x08 u16 slot, u8 childType, u8 childIndex
    //   0x0C u32 phase          the 0x517340 argument; kGrabNoPhase: no phase change
    //   0x10 i16 damage         life to take (0 for a phase change only)
    //   0x12 u16 pull           forward move in tenths of a unit (uEnemy30::pull), 0 none
    inline constexpr uint32_t kGrabNoPhase = 0xFFFFFFFFu;
    struct GrabEvent
    {
        uint32_t seq = 0;
        uint8_t target = 0;
        uint8_t enemyType = 0;
        EnemyNetId enemy;
        uint32_t phase = 0;
        int16_t damage = 0;
        uint16_t pull = 0;
    };
    inline size_t EncodedSize(const GrabEvent&) { return 20; }
    inline void Write(Writer& w, const GrabEvent& m)
    {
        w.U32(m.seq);
        w.U8(m.target);
        w.U8(m.enemyType);
        w.U16(m.enemy.room);
        WriteNetId(w, m.enemy);
        w.U32(m.phase);
        w.U16(static_cast<uint16_t>(m.damage));
        w.U16(m.pull);
    }
    inline bool Read(Reader& r, GrabEvent& m)
    {
        m.seq = r.U32();
        m.target = r.U8();
        m.enemyType = r.U8();
        uint16_t room = r.U16();
        ReadNetId(r, m.enemy, room);
        m.phase = r.U32();
        m.damage = static_cast<int16_t>(r.U16());
        m.pull = r.U16();
        return r.Ok() && m.seq != 0 && (m.target == enemy::kRebecca || m.target == enemy::kBilly);
    }

    // ---- PlayerDied (0x1D4), GameOver (0x1D5) -----------------------------------------------------

    enum class DeathCause : uint8_t
    {
        Unknown = 0,
        Enemy = 1,
        Poison = 2,
        Other = 3,
    };

    // The sender's own character died (only the controlling PC may kill its character).
    // Wire layout (12 bytes): 0x00 u8 character, 0x01 u8 cause (DeathCause), 0x02 u16 room,
    // 0x04 u16 slot + u8 childType + u8 childIndex of the killer (slot 0xFFFF: none),
    // 0x08 u32 frame.
    struct PlayerDied
    {
        uint8_t character = 0;
        DeathCause cause = DeathCause::Unknown;
        EnemyNetId killer; // room = the room the character died in
        uint32_t frame = 0;
    };
    inline size_t EncodedSize(const PlayerDied&) { return 12; }
    inline void Write(Writer& w, const PlayerDied& m)
    {
        w.U8(m.character);
        w.U8(static_cast<uint8_t>(m.cause));
        w.U16(m.killer.room);
        WriteNetId(w, m.killer);
        w.U32(m.frame);
    }
    inline bool Read(Reader& r, PlayerDied& m)
    {
        m.character = r.U8();
        uint8_t cause = r.U8();
        m.cause = static_cast<DeathCause>(cause);
        uint16_t room = r.U16();
        ReadNetId(r, m.killer, room);
        m.frame = r.U32();
        return r.Ok() && cause <= 3 && (m.character == enemy::kRebecca || m.character == enemy::kBilly);
    }

    enum class GameOverReason : uint8_t
    {
        PlayerDied = 1, // a character died: both PCs show the game over
        Retry = 2,      // the sender chose retry / continue on the game over screen
        Quit = 3,       // the sender quit to the title
    };

    // Wire layout (8 bytes): 0x00 u8 reason, 0x01 u8 character (who died, 0 none), 0x02 u16
    // reserved, 0x04 u32 frame.
    struct GameOver
    {
        GameOverReason reason = GameOverReason::PlayerDied;
        uint8_t character = 0;
        uint32_t frame = 0;
    };
    inline size_t EncodedSize(const GameOver&) { return 8; }
    inline void Write(Writer& w, const GameOver& m)
    {
        w.U8(static_cast<uint8_t>(m.reason));
        w.U8(m.character);
        w.U16(0);
        w.U32(m.frame);
    }
    inline bool Read(Reader& r, GameOver& m)
    {
        uint8_t reason = r.U8();
        m.reason = static_cast<GameOverReason>(reason);
        m.character = r.U8();
        r.U16();
        m.frame = r.U32();
        return r.Ok() && reason >= 1 && reason <= 3 && m.character <= enemy::kBilly;
    }

    // ---- HitEffect (0x1D6) ------------------------------------------------------------------------

    // The hit-effect calls of the enemies' damage entries (vtable +0x8C). Each class draws its hit
    // effects (blood, sparks, the zombie's fire and acid) from inside its damage entry, which only
    // runs on the room's owner (the other PC's enemies are puppets, and the hits it routes are
    // dropped there): the owner sends each call, and the other PC makes the same call on its puppet.
    // The attack effects (claws, bites, whips and the blood they draw on the player they hit) are
    // drawn from the attack routines and their hit checks, which a puppet doesn't run either: the
    // same way, with the player they hit (`target`, a character).
    enum class HitEffectFn : uint8_t
    {
        DispEffectDamage = 0, // uEnemyBase::enemyDispEffectDamage(pos, part = a, weapon = b), 0x4C8B80 (10 classes and the 1st Queen Leech)
        ZombieWeapon = 1,     // uEnemy10::dispEffectDamage(weapon = a), 0x41CAC0: the burning and acid rounds
        CrawlerDamage = 2,    // uEnemy2c::dispEffectDamage(weapon = a), 0x441A60 (Plague Crawler)
        StingerDamage = 3,    // uEnemy31::dispEffectDamage(weapon = a, b, c != 0), 0x459BD0 (Stinger)
        SpiderDamage = 4,     // uEnemy34::putDamageEffect() at pos (its hit position +0x6B30), 0x462F60
        LeechDamage = 5,      // uLeechBase::dispEffectDamage(a), 0x49BDC0
        MarcusDamage = 6,     // uEnemy43::dispEffectDamage(a), 0x4A7AB0
        // Attack effects (target: the player hit; pos relative to it).
        HunterAttack = 7,     // hunter::uEnemy2f::__PutAttackEffect(target, kind = a), 0x44BA50
        HunterHitSound = 8,   // hunter::uEnemy2f::__PlayHitSE(kind = a), 0x44ABC0
        StingerAttack = 9,    // uEnemy31::dispEffectAttack(target, pos, no = a, c != 0), 0x4599C0
        CerberusAttack = 10,  // uEnemy2a::dispEffectAttack(target, pos, kind = a), 0x4D4C70
        TyrantAttack = 11,    // uEnemy37::dispEffectAttack(target, pos, type = a, c != 0), 0x472910 (both Proto-Tyrants)
        CrawlerAttack = 12,   // uEnemy2c::dispEffectAttack(target, pos, kind = a, scale = b's bits), 0x441890
        SpiderAttack = 13,    // uEnemy34::putAttackEffect(target), 0x462C70
        MarcusAttack = 14,    // uEnemy43::dispEffectAttack(target, pos, kind = a, scale = b's bits), 0x4A78D0
        QueenHitSound = 15,   // queen01::uEnemy46::__PlayHitSE(kind = a), 0x4B7FF0 (1st Queen Leech; its blow's effect goes as EffectSpawn)
        EliminatorAttack = 16, // monkey::uEnemy39::__PutAttackEffect(target, kind = a), 0x47E2B0
        EliminatorHitSound = 17, // monkey::uEnemy39::__PlayHitSE(kind = a), 0x47E060
        LeechAttack = 18,     // uLeechBase::dispEffectAttack(scale = b's bits), 0x49BB00
        LeechCrush = 19,      // uLeechBase::dispEffectCrush(), 0x49BBD0
        // Effects of other owner-only code.
        ZombieBurst = 20,     // uEnemy10::effectBomb(part = a, b) drawn only (no kill count, no death report), 0x4256A0
        CenturionDamage = 21, // uEnemy3a's hit effect (kind = a, attacker = target) at pos (+0x6CA0, relative to the enemy), 0x485E00
        Count = 22,
    };

    // Whether fn's pos is relative to its target player (the attack effects), else to the enemy.
    inline bool HitEffectPosOnTarget(HitEffectFn fn)
    {
        return fn >= HitEffectFn::HunterAttack && fn <= HitEffectFn::EliminatorHitSound;
    }
    // Whether fn needs its target player (a character) on the receiver.
    inline bool HitEffectNeedsTarget(HitEffectFn fn)
    {
        switch (fn)
        {
        case HitEffectFn::HunterAttack:
        case HitEffectFn::StingerAttack:
        case HitEffectFn::CerberusAttack:
        case HitEffectFn::TyrantAttack:
        case HitEffectFn::CrawlerAttack:
        case HitEffectFn::SpiderAttack:
        case HitEffectFn::MarcusAttack:
        case HitEffectFn::EliminatorAttack:
        case HitEffectFn::CenturionDamage:
            return true;
        default:
            return false;
        }
    }

    // flags
    inline constexpr uint8_t kHitEffectFromPeer = 1; // the receiver's own player made the hit (it went there as EnemyHit)

    // Whether an enemy type's damage entry calls enemyDispEffectDamage itself (the generic blood at
    // the hit): zombies, Cerberus, crow, Hunter, Lurker, small bat, both Proto-Tyrants, Eliminator,
    // Giant Bat, the 2nd Queen Leech. The shooter's PC draws it at once for its own hits on such an
    // enemy, so it skips the owner's copy of that call (kHitEffectFromPeer).
    inline bool DrawsGenericBlood(uint8_t type)
    {
        return (type >= 0x10 && type <= 0x1A) || (type >= 0x50 && type <= 0x6B) || type == 0x2A || type == 0x2B || type == 0x2F ||
               type == 0x30 || type == 0x35 || type == 0x37 || type == 0x38 || type == 0x39 || type == 0x3C || type == 0x47;
    }

    // Wire layout (32 bytes):
    //   0x00 u16 room
    //   0x02 u16 slot, u8 childType, u8 childIndex   the enemy's net id
    //   0x06 u8  type           its arrange type (the receiver's unit must be the same)
    //   0x07 u8  fn             HitEffectFn
    //   0x08 u8  flags          kHitEffectFromPeer
    //   0x09 u8  c              StingerDamage's, StingerAttack's and TyrantAttack's bool (0 / 1)
    //   0x0A u8  target         the player the effect is on, a character (1 Rebecca, 2 Billy; 0 none)
    //   0x0B u8  reserved
    //   0x0C f32 pos[3]         the effect's position minus the target's (HitEffectPosOnTarget) or the enemy's
    //   0x18 i32 a, 0x1C i32 b  the call's other arguments (by fn; a float argument as its bits in b)
    struct HitEffect
    {
        EnemyNetId enemy;
        uint8_t type = 0;
        HitEffectFn fn = HitEffectFn::DispEffectDamage;
        uint8_t flags = 0;
        uint8_t c = 0;
        uint8_t target = 0;
        float pos[3] = {};
        int32_t a = 0;
        int32_t b = 0;
    };
    inline size_t EncodedSize(const HitEffect&) { return 32; }
    inline void Write(Writer& w, const HitEffect& m)
    {
        w.U16(m.enemy.room);
        WriteNetId(w, m.enemy);
        w.U8(m.type);
        w.U8(static_cast<uint8_t>(m.fn));
        w.U8(m.flags);
        w.U8(m.c);
        w.U8(m.target);
        w.U8(0);
        for (float p : m.pos)
            WriteF32(w, p);
        w.U32(static_cast<uint32_t>(m.a));
        w.U32(static_cast<uint32_t>(m.b));
    }
    inline bool Read(Reader& r, HitEffect& m)
    {
        uint16_t room = r.U16();
        ReadNetId(r, m.enemy, room);
        m.type = r.U8();
        uint8_t fn = r.U8();
        m.fn = static_cast<HitEffectFn>(fn);
        m.flags = r.U8();
        m.c = r.U8();
        m.target = r.U8();
        r.U8();
        for (float& p : m.pos)
            p = ReadF32(r);
        m.a = static_cast<int32_t>(r.U32());
        m.b = static_cast<int32_t>(r.U32());
        return r.Ok() && fn < static_cast<uint8_t>(HitEffectFn::Count) && !enemy::BadRoom(room) && m.enemy.Valid() && enemy::Finite(m.pos, 3) &&
               m.target <= enemy::kBilly && (m.target != 0 || !HitEffectNeedsTarget(m.fn));
    }

    // ---- EffectSpawn (0x1D7) ----------------------------------------------------------------------

    // A one-shot effect an enemy's routine (or damage entry) spawns itself with sGameEffect::callEffect at one of a
    // known list of call sites (the handle dropped, so the effect plays out alone). The owner sends the call; the
    // other PC makes it with its puppet as the unit (and its provider), the model mapped the same way.
    enum class SpawnModel : uint8_t
    {
        None = 0,   // no model (pos is in the world, sent relative to the enemy)
        Enemy = 1,  // the enemy itself
        Player = 2, // a player (modelChar), e.g. the one a hit landed on
    };
    inline constexpr uint8_t kSpawnSiteLimit = 64;

    // Wire layout (60 bytes):
    //   0x00 u16 room, 0x02 u16 slot, u8 childType, u8 childIndex   the enemy's net id
    //   0x06 u8  type           its arrange type
    //   0x07 u8  site           the call site (an index into both PCs' list)
    //   0x08 u8  model          SpawnModel
    //   0x09 u8  modelChar      the player's character for SpawnModel::Player (1 Rebecca, 2 Billy)
    //   0x0A u8  common         1: callEffectCommon (provider is a common provider id), 0: the enemy's provider
    //   0x0B u8  reserved
    //   0x0C u32 no             the effect number
    //   0x10 i32 joint          the model's joint (-1 none)
    //   0x14 u32 provider       the common provider id (common = 1)
    //   0x18 f32 pos[3]         the position (relative to the enemy when there is no model)
    //   0x24 f32 rot[3]
    //   0x30 u32 color[2]       the ColorParam's first two words
    //   0x38 u32 flags
    struct EffectSpawn
    {
        EnemyNetId enemy;
        uint8_t type = 0;
        uint8_t site = 0;
        SpawnModel model = SpawnModel::None;
        uint8_t modelChar = 0;
        uint8_t common = 0;
        uint32_t no = 0;
        int32_t joint = -1;
        uint32_t provider = 0;
        float pos[3] = {};
        float rot[3] = {};
        uint32_t color[2] = {};
        uint32_t flags = 0;
    };
    inline size_t EncodedSize(const EffectSpawn&) { return 60; }
    inline void Write(Writer& w, const EffectSpawn& m)
    {
        w.U16(m.enemy.room);
        WriteNetId(w, m.enemy);
        w.U8(m.type);
        w.U8(m.site);
        w.U8(static_cast<uint8_t>(m.model));
        w.U8(m.modelChar);
        w.U8(m.common);
        w.U8(0);
        w.U32(m.no);
        w.U32(static_cast<uint32_t>(m.joint));
        w.U32(m.provider);
        for (float p : m.pos)
            WriteF32(w, p);
        for (float p : m.rot)
            WriteF32(w, p);
        w.U32(m.color[0]);
        w.U32(m.color[1]);
        w.U32(m.flags);
    }
    inline bool Read(Reader& r, EffectSpawn& m)
    {
        uint16_t room = r.U16();
        ReadNetId(r, m.enemy, room);
        m.type = r.U8();
        m.site = r.U8();
        uint8_t model = r.U8();
        m.model = static_cast<SpawnModel>(model);
        m.modelChar = r.U8();
        m.common = r.U8();
        r.U8();
        m.no = r.U32();
        m.joint = static_cast<int32_t>(r.U32());
        m.provider = r.U32();
        for (float& p : m.pos)
            p = ReadF32(r);
        for (float& p : m.rot)
            p = ReadF32(r);
        m.color[0] = r.U32();
        m.color[1] = r.U32();
        m.flags = r.U32();
        bool modelOk = model <= 2 && m.modelChar <= enemy::kBilly && (m.model != SpawnModel::Player || m.modelChar != 0);
        return r.Ok() && m.site < kSpawnSiteLimit && modelOk && m.common <= 1 && !enemy::BadRoom(room) && m.enemy.Valid() &&
               enemy::Finite(m.pos, 3) && enemy::Finite(m.rot, 3);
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
    void Post(sync::Outbox& out, CombatMessage type, const T& m)
    {
        out.push_back(sync::OutMessage{static_cast<uint16_t>(type), Encode(m)});
    }

    // ---- Shot counter -----------------------------------------------------------------------------

    // Receiver side of ShotFired: how many new events a message stands for. The channel is
    // reliable and ordered, so this is normally 1; after a reconnect (counters restart) the first
    // message counts once. Repeats count 0.
    class ShotCounter
    {
    public:
        int Accept(uint8_t character, uint16_t counter)
        {
            int c = character == enemy::kBilly ? 1 : 0;
            if (!m_have[c])
            {
                m_have[c] = true;
                m_last[c] = counter;
                return 1;
            }
            uint16_t delta = static_cast<uint16_t>(counter - m_last[c]);
            if (delta == 0 || delta >= 0x8000)
                return 0;
            m_last[c] = counter;
            return delta > kMaxReplay ? kMaxReplay : delta;
        }
        void Reset() { m_have[0] = m_have[1] = false; }

        static constexpr int kMaxReplay = 4; // never replay a burst of more than this at once

    private:
        bool m_have[2] = {};
        uint16_t m_last[2] = {};
    };
}
