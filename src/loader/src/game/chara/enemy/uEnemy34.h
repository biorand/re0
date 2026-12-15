#pragma once

// prog\game\chara\enemy\uEnemy34.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// The giant spider (chara type 0x34).
    /// @address vtable 0xCC01A8
    class uEnemy34 : public uEnemyBase
    {
    public:
        uint8_t _6A10[0x6AE8 - 0x6A10];
        /// +0x6AE8, the surface it is on (0..2: floor, wall, ceiling). Routine 1 (0x45DA30) runs
        /// sub-tables picked by it, 0xD7EA84[surface][sub] then 0xD7EB8C[surface][sub], with 16 to 29
        /// subs each; a sub of another surface runs whatever follows the table.
        int32_t mSurface;
    };
    static_assert(offsetof(uEnemy34, mSurface) == 0x6AE8);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
