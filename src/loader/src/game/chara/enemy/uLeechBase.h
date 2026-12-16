#pragma once

// prog\game\chara\enemy\uLeechBase.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstdint>

namespace game::chara
{
    /// The leeches' base (chara types 0x40..0x42).
    class uLeechBase : public uEnemyBase
    {
    public:
        /// The effect of its lunge (move10_Brush 0x495984).
        /// @address 0x49BB00
        void dispEffectAttack(float scale);
        static constexpr uintptr_t kDispEffectAttack = 0x49BB00;

        /// The effect of it landing on the floor (move10_Walk_Floor 0x49395D).
        /// @address 0x49BBD0
        void dispEffectCrush();
        static constexpr uintptr_t kDispEffectCrush = 0x49BBD0;

        /// Its hit effect, drawn from its damage entry (0x49F43A).
        /// @address 0x49BDC0
        void dispEffectDamage(int32_t kind);
        static constexpr uintptr_t kDispEffectDamage = 0x49BDC0;
        /// +0x6B5C, the player it goes for (selectTarget 0x49FE90).
        static constexpr uint32_t kTargetField = 0x6B5C;
    };
}