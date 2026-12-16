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
        /// The effect of its bite on `target`, from its hit check (isAttackHitMain 0x45F6E1).
        /// @address 0x462C70
        void putAttackEffect(uCharaBase* target);
        static constexpr uintptr_t kPutAttackEffect = 0x462C70;

        /// Its hit effect at mDamagePos, drawn from its damage entry (0x460D73) after it stored the hit there.
        /// @address 0x462F60
        void putDamageEffect();
        static constexpr uintptr_t kPutDamageEffect = 0x462F60;

        uint8_t _6A10[0x6AE8 - 0x6A10];
        /// +0x6AE8, the surface it is on (0..2: floor, wall, ceiling). Routine 1 (0x45DA30) runs
        /// sub-tables picked by it, 0xD7EA84[surface][sub] then 0xD7EB8C[surface][sub], with 16 to 29
        /// subs each; a sub of another surface runs whatever follows the table.
        int32_t mSurface;
        uint8_t _6AEC[0x6B30 - 0x6AEC];
        float mDamagePos[3]; ///< +0x6B30, the last hit's position (the damage entry writes it, 0x460D33).
        /// +0x6A5C, the player it goes for (selectTarget 0x464BE0).
        static constexpr uint32_t kTargetField = 0x6A5C;
    };
    static_assert(offsetof(uEnemy34, mSurface) == 0x6AE8);
    static_assert(offsetof(uEnemy34, mDamagePos) == 0x6B30);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
