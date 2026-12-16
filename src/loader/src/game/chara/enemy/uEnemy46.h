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

        /// Picks its target (mpTarget) from __BeforeMain (kSetTargetInBeforeMain) every frame: with kLockOnCharacter set
        /// in mAiFlags it is mpRebecca (kLockOnRebecca set) or mpBilly, else the nearer of mpMain and mpSub. It reads
        /// the chosen one's chara id with no null check. (The symbol list puts the name at 0x4BA290, a jump target
        /// inside it.)
        /// @address 0x4BA270
        void __SetTarget();
        static constexpr uintptr_t kSetTarget = 0x4BA270;
        static constexpr uintptr_t kSetTargetInBeforeMain = 0x4B5E3A;

        uint8_t _6A10[0x6CE8 - 0x6A10];
        uint32_t mAiFlags; ///< +0x6CE8: kLockOnCharacter, kLockOnRebecca (__SetTarget, 0x4BA2CE).
        static constexpr uint32_t kLockOnCharacter = 2;
        static constexpr uint32_t kLockOnRebecca = 4;
        uint8_t _6CEC[0x6D58 - 0x6CEC];
        /// +0x6D58, the controlled player (sPlayer::getMain) while it is in its scene, else null: __SetPointer
        /// (0x4BA0A0) fills both slots from onUpdate every frame.
        uCharaBase* mpMain;
        uint8_t _6D5C[0x6D68 - 0x6D5C];
        uCharaBase* mpSub; ///< +0x6D68, the partner (sPlayer::getSub) while it is enabled and in its scene, else null.
        uint8_t _6D6C[0x6D78 - 0x6D6C];
        uCharaBase* mpRebecca; ///< +0x6D78, whichever of mpMain / mpSub has chara id 1..3, else null (__SetPointer).
        uint8_t _6D7C[0x6D88 - 0x6D7C];
        uCharaBase* mpBilly; ///< +0x6D88, whichever of them has another chara id, else null (__SetPointer).
        uint8_t _6D8C[0x6D98 - 0x6D8C];
        uCharaBase* mpTarget; ///< +0x6D98, the player it goes for (__SetTarget; its whip's struggle asks about it).
    };
    static_assert(offsetof(uEnemy46, mpMain) == 0x6D58);
    static_assert(offsetof(uEnemy46, mpSub) == 0x6D68);
    static_assert(offsetof(uEnemy46, mAiFlags) == 0x6CE8);
    static_assert(offsetof(uEnemy46, mpRebecca) == 0x6D78);
    static_assert(offsetof(uEnemy46, mpBilly) == 0x6D88);
    static_assert(offsetof(uEnemy46, mpTarget) == 0x6D98);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
