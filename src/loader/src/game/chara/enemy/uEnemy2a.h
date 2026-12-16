#pragma once

// prog\game\chara\enemy\uEnemy2a.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// Cerberus (chara type 0x2A).
    /// @address vtable 0xCC3FE8
    class uEnemy2a : public uEnemyBase
    {
    public:
        /// The effect of its bite `kind` on `target` at `pos` (the blood, the neck bite's), from its routines
        /// (move10BiteNeck, calcHitFunc). Its callers pass mpTarget and +0x6AD0; it reads mpTarget itself too.
        /// @address 0x4D4C70
        void dispEffectAttack(uCharaBase* target, float* pos, uint32_t kind);
        static constexpr uintptr_t kDispEffectAttack = 0x4D4C70;

        /// Its pin is routine 1 sub 6 (0x4CE9C0). Step 1 holds the player (think 2/8) and runs a timer down
        /// (+0x6A20, from 230): by the frame's delta, or on a frame its target struggles (enemyLeverCheck) by
        /// getLeverCheckConutBias × 4, × 2 for the controlled player in Danger (condition 2, 0x4CF05D). When the timer is
        /// out past motion frame 100 the dog lets go (grab phase 1, step 2); when its motion ends first it bites
        /// the player dead (step 4: hit group 1 index 5 at any HP, 0x4CF161). The return address of its
        /// getLeverCheckConutBias call for a target that isn't the controlled player (0x4CF0CF).
        static constexpr uintptr_t kPinOtherWeightReturn = 0x4CF0D4;

        uint8_t _6A10[0x6B28 - 0x6A10];
        uCharaBase* mpTarget; ///< +0x6B28, the player it goes for.
    };
    static_assert(offsetof(uEnemy2a, mpTarget) == 0x6B28);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
