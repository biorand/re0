#pragma once

// prog\game\chara\enemy\monkey\uEnemy39.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstdint>

namespace game::chara::monkey
{
    /// The Eliminator (chara type 0x39).
    /// @address vtable 0xCC0CB0
    class uEnemy39 : public uEnemyBase
    {
    public:
        /// The sound of its blow `kind` hitting, after __PutAttackEffect (0x47CE04).
        /// @address 0x47E060
        void __PlayHitSE(int32_t kind);
        static constexpr uintptr_t kPlayHitSE = 0x47E060;

        /// Its drool: on a random timer (+0x6B40), from the end of its routine 1 (enemyMove's tail jump at 0x4803CE).
        /// @address 0x47E900
        void __PutSlaverEffect();

        /// The effect of its blow `kind` on `target`, from its AI (__move_step 0x478864, 0x479A38, and its hit
        /// check 0x47CDFA).
        /// @address 0x47E2B0
        void __PutAttackEffect(uCharaBase* target, int32_t kind);
        static constexpr uintptr_t kPutAttackEffect = 0x47E2B0;
        /// +0x6CB4, the player it goes for (__SetTarget 0x47FDC0; its grabs check it).
        static constexpr uint32_t kTargetField = 0x6CB4;
    };
}
