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
        /// Its hit effect for weapon on part, drawn from its damage entry (0x45AF11, 0x45AF36; the last argument is 1
        /// on one branch, 0 on the other).
        /// @address 0x459BD0
        void dispEffectDamage(uint32_t weapon, int32_t part, bool first);
        static constexpr uintptr_t kDispEffectDamage = 0x459BD0;
    };
}