#pragma once

// prog\game\chara\enemy\uEnemy2a.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstdint>

namespace game::chara
{
    /// Cerberus (chara type 0x2A).
    /// @address vtable 0xCC3FE8
    class uEnemy2a : public uEnemyBase
    {
    public:
        /// Its pin is routine 1 sub 6 (0x4CE9C0). Step 1 holds the player (think 2/8) and runs a timer down
        /// (+0x6A20, from 230): by the frame's delta, or on a frame its target struggles (enemyLeverCheck) by
        /// getLeverCheckConutBias × 4, × 2 for the controlled player in Danger (condition 2, 0x4CF05D). When the timer is
        /// out past motion frame 100 the dog lets go (grab phase 1, step 2); when its motion ends first it bites
        /// the player dead (step 4: hit group 1 index 5 at any HP, 0x4CF161). The return address of its
        /// getLeverCheckConutBias call for a target that isn't the controlled player (0x4CF0CF).
        static constexpr uintptr_t kPinOtherWeightReturn = 0x4CF0D4;
    };
}
