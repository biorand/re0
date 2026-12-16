#pragma once

// prog\game\chara\enemy\uEnemy10.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// The zombie (chara types 0x10, 0x11..0x1A and 0x50.. share its damage entry 0x4200C0).
    /// @address vtable 0xCBDCD8
    class uEnemy10 : public uEnemyBase
    {
    public:
        /// The effect of weapon's round, drawn from the damage entry after the blood (0x4203E1): weapons 7..0x1A by a
        /// table, the burning round's effectGFire and the acid round's effectGHSO4; nothing for the others.
        /// @address 0x41CAC0
        void dispEffectDamage(uint32_t weapon);
        static constexpr uintptr_t kDispEffectDamage = 0x41CAC0;

        /// The burst of its head (`part` 2) or its legs (4), with its sound: from its damage entry
        /// (checkBranchToBombHead 0x41ABB7), damageBombLegs (0x422CFB), dieBombHead (0x4240ED) and the crawl bite
        /// (0x4274E1, 0x427802). Besides the effects it counts the kill for the achievements (onUniqueAction,
        /// kEffectBombUniqueAction*), runs deadCheck (kEffectBombDeadCheck) when its HP is out, and hides the
        /// burst part (enemyChangeObject).
        /// @address 0x4256A0
        void effectBomb(uint32_t part, int32_t arg);
        static constexpr uintptr_t kEffectBomb = 0x4256A0;
        /// effectBomb's calls of sAchievementUnlocker::onUniqueAction (legs, head) and of deadCheck.
        static constexpr uintptr_t kEffectBombUniqueActionLegs = 0x4257DA;
        static constexpr uintptr_t kEffectBombUniqueActionHead = 0x42585E;
        static constexpr uintptr_t kEffectBombDeadCheck = 0x425870;

        uint8_t _6A10[0x6AB0 - 0x6A10];
        uint8_t mVariant; ///< +0x6AB0, 0..2, rolled at the first spawn (0x420CE0); picks the walk motions.
        uint8_t _6AB1[0x6B80 - 0x6AB1];
        uCharaBase* mpTarget; ///< +0x6B80, the player it goes for.
    };
    static_assert(offsetof(uEnemy10, mVariant) == 0x6AB0);
    static_assert(offsetof(uEnemy10, mpTarget) == 0x6B80);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
