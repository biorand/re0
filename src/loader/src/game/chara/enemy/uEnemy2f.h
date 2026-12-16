#pragma once

// prog\game\chara\enemy\hunter\uEnemy2f.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstdint>

namespace game::chara::hunter
{
    /// The Hunter (chara type 0x2F).
    /// @address vtable 0xCBF9A0
    class uEnemy2f : public uEnemyBase
    {
    public:
        /// The effect of its blow `kind` on `target` (the claw's slash and the blood), from its hit checks
        /// (__IsAttackHitMain 0x446A91, 0x44992A), which run in its AI routine only.
        /// @address 0x44BA50
        void __PutAttackEffect(uCharaBase* target, int32_t kind);
        static constexpr uintptr_t kPutAttackEffect = 0x44BA50;

        /// The sound of its blow `kind` hitting (sBH0Sound::FXReq3D), right after __PutAttackEffect.
        /// @address 0x44ABC0
        void __PlayHitSE(int32_t kind);
        static constexpr uintptr_t kPlayHitSE = 0x44ABC0;
    };
}
