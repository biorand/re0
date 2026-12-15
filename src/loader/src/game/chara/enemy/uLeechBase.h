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
        /// Its hit effect, drawn from its damage entry (0x49F43A).
        /// @address 0x49BDC0
        void dispEffectDamage(int32_t kind);
        static constexpr uintptr_t kDispEffectDamage = 0x49BDC0;
    };
}