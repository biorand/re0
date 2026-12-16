#pragma once

// prog\game\chara\enemy\uEnemy2c.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstdint>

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
    };
}