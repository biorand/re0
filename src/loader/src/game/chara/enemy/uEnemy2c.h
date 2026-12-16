#pragma once

// prog\game\chara\enemy\uEnemy2c.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// The Plague Crawler (chara types 0x2C..0x2E).
    /// @address vtable 0xCBF5F8
    class uEnemy2c : public uEnemyBase
    {
    public:
        /// The effect of its attack `kind` on `target` at `pos`, from its routines (move10Run, move10Dive).
        /// @address 0x441890
        void dispEffectAttack(uCharaBase* target, const float* pos, uint32_t kind, float scale);
        static constexpr uintptr_t kDispEffectAttack = 0x441890;
        /// One-shot effects its AI spawns itself (callEffect, the handle dropped): move10Run's (effect 7 at its
        /// sight, the lunges') and scenarioEat's.
        static constexpr uintptr_t kRoutineSpawns[] = {0x43D56C, 0x43D643, 0x43DAC5, 0x43FAE8};

        /// Its hit effect for weapon, drawn from its damage entry (0x442C44).
        /// @address 0x441A60
        void dispEffectDamage(uint32_t weapon);
        static constexpr uintptr_t kDispEffectDamage = 0x441A60;
        /// +0x6AB0, the player it goes for (selectTarget 0x444470, from onUpdate every frame).
        static constexpr uint32_t kTargetField = 0x6AB0;

        uint8_t _6A10[0x6A50 - 0x6A10];
        /// +0x6A50, the attacker of its last hit: only its hit entry sets it (onHit2 0x442B68). Its damage routines
        /// (damageLarge 0x43E400) and its deaths (routine 2's dead table 0xD7C830: subs 4-9, 14, 15 and 20-23 run
        /// 0x43EC30) turn it to face that attacker with no null check.
        uCharaBase* mpHitBy;
    };
    static_assert(offsetof(uEnemy2c, mpHitBy) == 0x6A50);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif