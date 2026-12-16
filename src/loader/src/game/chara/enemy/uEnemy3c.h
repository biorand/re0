#pragma once

// prog\game\chara\enemy\uEnemy3c.cpp

#include "game/chara/enemy/uEnemy35.h"
#include "game/chara/enemy/uEnemyBase.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// The Infected Bat (chara type 0x3C, ch01). Its init (0x490F90) makes its eight small bats (0x35) with
    /// sGameChara::create (0x51FA20, at 0x490FEC) and puts each to sleep (uEnemy35::smallBatDead); its routines wake
    /// them (uEnemy35::smallBatRevive from 0x49019C and 0x49049A) and its death (dieNormal 0x48F590) puts them back.
    class uEnemy3c : public uEnemyBase
    {
    public:
        static constexpr int kType = 0x3C;
        static constexpr int kBatCount = 8;
        static constexpr int kBatType = 0x35;

        uint8_t _6A10[0x1416C - 0x6A10];
        uEnemy35* mpBats[kBatCount]; ///< +0x1416C, its small bats (arrangeSlot -1).
    };
    static_assert(offsetof(uEnemy3c, mpBats) == 0x1416C);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
