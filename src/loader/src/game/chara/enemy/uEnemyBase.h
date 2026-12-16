#pragma once

// prog\game\chara\enemy\uEnemyBase.cpp

#include "game/chara/uCharaBase.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// The base of the enemies (DTI 0xDCE4A0, size 0x6A10). Every enemy's update runs its AI as routine, sub and
    /// step (see the Co-op wiki page, Enemy puppets).
    /// @address vtable 0xCC3A60
    class uEnemyBase : public uCharaBase
    {
    public:
        /// What a hit carries to the damage entry (0x528F50 builds it for a melee hit).
        struct HitInfo
        {
            int32_t mLevel;   ///< +0x00
            uint32_t mWeapon; ///< +0x04
            uint32_t mExtra1; ///< +0x08
            uint32_t mExtra2; ///< +0x0C
            void* mpAttacker; ///< +0x10
            uint8_t mMelee;   ///< +0x14
            uint8_t _15[3];
        };

        /// Reports the enemy's death once its HP is out (the kill count, the death flags; sEnemy::notifyEnemyDead).
        /// @address 0x4C81B0
        void deadCheck();
        static constexpr uintptr_t kDeadCheck = 0x4C81B0;

        /// The hit effect for weapon at hitPos (what the zombie's damage entry shows, 0x4203D6).
        /// @address 0x4C8B80
        void enemyDispEffectDamage(float* hitPos, int part, uint32_t weapon);
        static constexpr uintptr_t kEnemyDispEffectDamage = 0x4C8B80;

        /// Whether `target` struggles this frame, which runs a grab's or a pin's timer down faster (every grabbing
        /// enemy asks it each frame: zombies, Cerberus, crows, Plague Crawlers, Hunters, Eliminators, leeches, Marcus).
        /// The controlled player struggles when its think says so (vtable +0x34: a struggle button pressed); any
        /// other player (the AI partner) rolls one by its HP: above 100 one frame in 4, above 70 one in 8, above 30
        /// one in 32, else one in 64.
        /// @address 0x4C8ED0
        bool enemyLeverCheck(uCharaBase* target);
        static constexpr uintptr_t kTargetStruggles = 0x4C8ED0;

        /// How much one struggle of `target` counts: padStruggleWeight for the controlled player while it plays
        /// on a gamepad (sGamePad::mPadInput), else 1. The callers multiply it by their own factor.
        /// @address 0x4CAAE0
        float getLeverCheckConutBias(uCharaBase* target);
        static constexpr uintptr_t kStruggleWeight = 0x4CAAE0;

        /// 1.5: a struggle's weight on a gamepad (getLeverCheckConutBias).
        /// @address 0xD85B3C
        static inline const float& padStruggleWeight = interop::ref<const float>(0xD85B3C);

        /// The enemy classes' code, uEnemy10's to uEnemy2a's (where an enemy reads its target's think state).
        static constexpr uintptr_t kCodeBegin = 0x419000;
        static constexpr uintptr_t kCodeEnd = 0x4DA100;

        /// A hit (vtable +0x8C).
        /// @address vtable +0x8C
        uint32_t onHit2(void* attacker, float* hitPos, HitInfo* info)
        {
            return interop::vcall<0x8C, &uEnemyBase::onHit2>(this, attacker, hitPos, info);
        }

        /// Starts an AI action: routine, sub and step, with its argument.
        /// @address vtable +0xFC
        void setRoutine(uint32_t routine, uint32_t sub, uint32_t step, uint32_t arg)
        {
            interop::vcall<0xFC, &uEnemyBase::setRoutine>(this, routine, sub, step, arg);
        }

        uint8_t _67A0[0x67A4 - 0x67A0];
        uint32_t mRoutine; ///< +0x67A4, the AI routine (0..4).
        uint32_t mSub;     ///< +0x67A8
        uint32_t mStep;    ///< +0x67AC
        uint32_t mArg;     ///< +0x67B0
        uint8_t _67B4[0x67C4 - 0x67B4];
        /// +0x67C4 (getActFlg 0x4CA520, setActFlg 0x4CC1D0). Marcus's 0x41 leech: 0xFFFF while parked in Marcus,
        /// ready to be thrown; 0 once thrown (uEnemy43::leechUpdate); its death (dead_Normal 0x4985D0) parks it again.
        uint32_t mActFlg;
        uint32_t mPose; ///< +0x67C8
        uint8_t _67CC[0x6810 - 0x67CC];
        float mVelocity[4]; ///< +0x6810
        uint8_t _6820[0x6840 - 0x6820];
        uint32_t mAttr[4]; ///< +0x6840
        uint8_t _6850[0x6860 - 0x6850];
        uCharaBase* mpLastAttacker; ///< +0x6860
        uint32_t mLastWeapon;       ///< +0x6864
        uint8_t _6868[0x6A0C - 0x6868];
        uint32_t mState; ///< +0x6A0C
    };
    static_assert(sizeof(uEnemyBase::HitInfo) == 0x18);
    static_assert(offsetof(uEnemyBase::HitInfo, mpAttacker) == 0x10);
    static_assert(offsetof(uEnemyBase::HitInfo, mMelee) == 0x14);
    static_assert(offsetof(uEnemyBase, mRoutine) == 0x67A4);
    static_assert(offsetof(uEnemyBase, mArg) == 0x67B0);
    static_assert(offsetof(uEnemyBase, mActFlg) == 0x67C4);
    static_assert(offsetof(uEnemyBase, mPose) == 0x67C8);
    static_assert(offsetof(uEnemyBase, mVelocity) == 0x6810);
    static_assert(offsetof(uEnemyBase, mAttr) == 0x6840);
    static_assert(offsetof(uEnemyBase, mpLastAttacker) == 0x6860);
    static_assert(offsetof(uEnemyBase, mLastWeapon) == 0x6864);
    static_assert(offsetof(uEnemyBase, mState) == 0x6A0C);
    static_assert(sizeof(uEnemyBase) == 0x6A10);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
