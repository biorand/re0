#pragma once

// prog\game\chara\enemy\uEnemy3a.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// The Centurion (chara type 0x3A).
    /// @address vtable 0xCC13D8
    class uEnemy3a : public uEnemyBase
    {
    public:
        static constexpr int kType = 0x3A;

        /// Its hit effect (no Switch name; it follows dispEffect): `kind` from the damage entry, the effect at
        /// mDamagePos on the joint nearest to it, toward `attacker` (null: nothing). Called from its damage entry
        /// only (0x48799E).
        /// @address 0x485E00
        void dispEffectDamage(int32_t kind, uCharaBase* attacker);
        static constexpr uintptr_t kDispEffectDamage = 0x485E00;
        /// One-shot effect of its hit check (callHitFunc, callEffect with the handle dropped).
        static constexpr uintptr_t kRoutineSpawns[] = {0x4847B5};

        uint8_t _6A10[0x6C98 - 0x6A10];
        /// +0x6C98, the captive Rebecca (uEnemy3bRebecca, chara 0x3B, a uPlayerBase with Rebecca's costume, arrangeSlot -1),
        /// made in its setCharaResource (0x488F50) on each PC and hung from its joint 7 (moveRebecca 0x4872B0, from its
        /// update). Only its routines set her motions (setEnemyAnim2Reb 0x489020: routine 1 sub 4 move10Atck_Rebecca,
        /// motions 7 and 9; idle 0x10 / 0x11); she takes no damage.
        uCharaBase* mpRebecca;
        uint8_t _6C9C[0x6CA0 - 0x6C9C];
        float mDamagePos[4]; ///< +0x6CA0, the last hit's position (the damage entry writes it).
        /// +0x6CE0, the player it goes for (selectTarget 0x488D60, from onUpdate every frame).
        static constexpr uint32_t kTargetField = 0x6CE0;
    };
    static_assert(offsetof(uEnemy3a, mpRebecca) == 0x6C98);
    static_assert(offsetof(uEnemy3a, mDamagePos) == 0x6CA0);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
