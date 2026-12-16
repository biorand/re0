#pragma once

// prog\game\chara\enemy\queen01\uEnemy46.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara::queen01
{
    /// The first Queen Leech (chara type 0x46).
    /// @address vtable 0xCC3248
    class uEnemy46 : public uEnemyBase
    {
    public:
        /// The sound of its blow `kind` hitting, after __PutAttackEffect (0x4B7495).
        /// @address 0x4B7FF0
        void __PlayHitSE(int32_t kind);
        static constexpr uintptr_t kPlayHitSE = 0x4B7FF0;

        /// The effect of its blow `kind` on `target`, from its hit check (__IsAttackHitMain 0x4B748D): one spawn
        /// (callEffect with a common provider, the handle dropped: kAttackSpawnsCommon) for each of the blow's parts
        /// whose position (+0x6C60, stride 0x10, the AI's) isn't zero. A puppet's are zero, so co-op replays the
        /// spawns, not the call.
        static constexpr uintptr_t kAttackSpawnsCommon[] = {0x4B84D0, 0x4B8524};

        /// Picks its target (+0x6D98) between mpMain and mpSub by distance, from __BeforeMain (kSetTargetInBeforeMain)
        /// every frame, and reads the chosen one's chara id with no null check: with both slots empty it reads null.
        /// (The symbol list puts the name at 0x4BA290, a jump target inside it.)
        /// @address 0x4BA270
        void __SetTarget();
        static constexpr uintptr_t kSetTarget = 0x4BA270;
        static constexpr uintptr_t kSetTargetInBeforeMain = 0x4B5E3A;

        uint8_t _6A10[0x6D58 - 0x6A10];
        /// +0x6D58, the controlled player (sPlayer::getMain) while it is in its scene, else null: __SetPointer
        /// (0x4BA0A0) fills both slots from onUpdate every frame.
        uCharaBase* mpMain;
        uint8_t _6D5C[0x6D68 - 0x6D5C];
        uCharaBase* mpSub; ///< +0x6D68, the partner (sPlayer::getSub) while it is enabled and in its scene, else null.
    };
    static_assert(offsetof(uEnemy46, mpMain) == 0x6D58);
    static_assert(offsetof(uEnemy46, mpSub) == 0x6D68);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
