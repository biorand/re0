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
        /// Its hit effect for weapon, drawn from its damage entry (0x442C44).
        /// @address 0x441A60
        void dispEffectDamage(uint32_t weapon);
        static constexpr uintptr_t kDispEffectDamage = 0x441A60;
    };
}