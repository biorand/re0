#pragma once

// prog\game\chara\enemy\uEnemy31.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstdint>

namespace game::chara
{
    /// The Stinger (chara type 0x31).
    /// @address vtable 0xCBFE58
    class uEnemy31 : public uEnemyBase
    {
    public:
        /// The effect of its attack (effect `no`) on `target` at `pos`, from its hit check (callHitFunc 0x4587A9).
        /// @address 0x4599C0
        void dispEffectAttack(uCharaBase* target, float* pos, uint32_t no, bool flag);
        static constexpr uintptr_t kDispEffectAttack = 0x4599C0;
        /// One-shot effects its AI and damage entry spawn themselves (callEffect, the handle dropped): move10Alert's
        /// seven, callHitFunc's (a hit on its target, at the target's nearest joint) and checkCrashArmor's.
        static constexpr uintptr_t kRoutineSpawns[] = {0x4566F9, 0x456B41, 0x456E55, 0x457250, 0x4572A5, 0x4573B9, 0x45740E, 0x45881D, 0x45979D};

        /// Its hit effect for weapon on part, drawn from its damage entry (0x45AF11, 0x45AF36; the last argument is 1
        /// on one branch, 0 on the other).
        /// @address 0x459BD0
        void dispEffectDamage(uint32_t weapon, int32_t part, bool first);
        static constexpr uintptr_t kDispEffectDamage = 0x459BD0;
        /// +0x6A30, the player it goes for (selectTarget 0x45B9B0, from onUpdate every frame).
        static constexpr uint32_t kTargetField = 0x6A30;
    };
}