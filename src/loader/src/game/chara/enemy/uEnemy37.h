#pragma once

// prog\game\chara\enemy\uEnemy37.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstdint>

namespace game::chara
{
    /// The Proto-Tyrant (chara type 0x37; the second one, 0x38, shares its damage entry 0x475330).
    /// @address vtable 0xCC08C0
    class uEnemy37 : public uEnemyBase
    {
    public:
        /// The effect of its attack `type` on `target` at `pos` (claws, the blood), from its routines' hit checks
        /// (move10Thrust 0x46E808, callHitFunc 0x470C88 under checkAtHit); its update calls it too (0x4758BE), for
        /// what every PC draws itself.
        /// @address 0x472910
        void dispEffectAttack(uCharaBase* target, const float* pos, uint32_t type, bool flag);
        static constexpr uintptr_t kDispEffectAttack = 0x472910;
        /// The call in its update (not an attack of the AI).
        static constexpr uintptr_t kDispEffectAttackInUpdate = 0x4758BE;
        /// One-shot effects of its routines (callEffect, the handle dropped): move10Thrust's, move10Wait's,
        /// move10Walk's and checkAtHit's two.
        static constexpr uintptr_t kRoutineSpawns[] = {0x46EB32, 0x46F962, 0x46FDF7, 0x470E78, 0x47126C};
        /// +0x6A9C, the player it goes for: selectTarget (0x475E20, from onUpdate every frame) takes the nearer player, or
        /// while attrC (+0x6848) & 3 the character named by & 1 (Rebecca) else Billy. Each attack's first step locks it
        /// on the character of this field (setAttackFlg(1 or 2), e.g. 0x46F766). The second Proto-Tyrant (0x38) too.
        static constexpr uint32_t kTargetField = 0x6A9C;
    };
}
