#pragma once

// prog\game\chara\enemy\uEnemy47.cpp

#include "game/chara/enemy/uEnemyBase.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// The Queen Leech (chara type 0x47). Its update runs its AI itself (routine 1: 16 subs from 0xD85338, after
    /// 0x4C43B0 picks the target), not through the routine thunks; its spit attack is a second state machine, outside
    /// the routine (see the Co-op wiki page, M10 and M12).
    /// @address vtable 0xCC3710
    class uEnemy47 : public uEnemyBase
    {
    public:
        static constexpr uint32_t kMotionCount = 26;
        /// One-shot effects of its AI (callEffect, the handle dropped): move10routineRetreat's two,
        /// move10routineThreat's and move10routineBigDamage's five, and pleatProc's (0x4C2D20, from its update at 0x4C23DF,
        /// which a puppet skips: its pleat effect 2).
        static constexpr uintptr_t kRoutineSpawns[] = {0x4BD1B4, 0x4BD384, 0x4BD53E, 0x4BE6A0, 0x4BEE3F, 0x4BF362, 0x4BF54C, 0x4BFCB7, 0x4C398F};

        /// A sound by motion frame: a motion's list ends at frame -1 (0x4C1670 plays them).
        struct SoundEvent
        {
            float mFrame; ///< +0x00
            uint16_t mSe; ///< +0x04
            uint8_t mVolume; ///< +0x06
            uint8_t _07;
        };

        /// One of the four spit globs.
        struct Glob
        {
            void* mpEffect[2]; ///< +0x00, its two effects (null when it doesn't fly).
            uint8_t _08[0x10 - 0x08];
            float mVelocity[4]; ///< +0x10
            float mLastPos[4];  ///< +0x20
            uint32_t mFrame;    ///< +0x30, mod 4: hits are tested every 4th frame.
            uint8_t _34[0x40 - 0x34];
        };

        /// Its sub-model motions (vtable +0xC4): flags is what its update passes for the idles.
        /// @address 0x4C05F0
        void animSetSub(uint32_t layer, uint32_t motion, uint32_t flags, float interp, uint32_t a5);

        /// The spit globs' hit test (vtable +0x100) on player.
        /// @address 0x4C0C80
        uint32_t checkObjAtari(void* player, float* pos, float radius);

        /// Its update (vtable +0xA4, hides uCharaBase::onUpdate): the AI, the spit machine, the motions.
        /// @address 0x4C21E0
        void onUpdate();

        /// The spit machine, called by the update. Returns at once unless both players (mpRebecca, mpBilly) are set.
        /// @address 0x4C2D20
        void spitMachine();

        uCharaBase* mpRebecca; ///< +0x6A10, only the AI fills it (0x4C1540: a player whose char id 0x522AF0 is 1..3); the target pick's default.
        uCharaBase* mpBilly;   ///< +0x6A14 (0x4C1540: any other player)
        uint32_t mBossFlags;   ///< +0x6A18, 0x1 a pending motion; 0x10 / 0x200 worked out by the update.
        uCharaBase* mpTarget;  ///< +0x6A1C
        uint8_t _6A20[0x6A24 - 0x6A20];
        uint32_t mMotionIndex; ///< +0x6A24, 0..25.
        uint8_t _6A28[0x6A48 - 0x6A28];
        uint32_t mSoundIndex; ///< +0x6A48, the next of the motion's sounds.
        uint8_t _6A4C[0x6A78 - 0x6A4C];
        uint32_t mSpitTimer; ///< +0x6A78
        uint8_t _6A7C[0x6AA0 - 0x6A7C];
        uint32_t mSpitState; ///< +0x6AA0, 0 idle, 1 attack, 2 range check.
        uint32_t mSpitSub;   ///< +0x6AA4, attack: 0 mouth motion 0x11, 1 wait, 2 spawn the globs, 3..5.
        uint8_t _6AA8[0x6B10 - 0x6AA8];
        Glob mGlobs[4]; ///< +0x6B10

        /// Each motion's first sound (an index into sSoundEvents).
        /// @address 0xCC36A0
        static inline const uint32_t (&sSoundStart)[kMotionCount] = interop::ref<const uint32_t[kMotionCount]>(0xCC36A0);

        /// The sounds of all its motions.
        /// @address 0xD84C58
        static inline const SoundEvent* const sSoundEvents = &interop::ref<const SoundEvent>(0xD84C58);
    };
    static_assert(sizeof(uEnemy47::SoundEvent) == 8);
    static_assert(sizeof(uEnemy47::Glob) == 0x40);
    static_assert(offsetof(uEnemy47, mpRebecca) == 0x6A10);
static_assert(offsetof(uEnemy47, mpBilly) == 0x6A14);
    static_assert(offsetof(uEnemy47, mpTarget) == 0x6A1C);
    static_assert(offsetof(uEnemy47, mMotionIndex) == 0x6A24);
    static_assert(offsetof(uEnemy47, mSoundIndex) == 0x6A48);
    static_assert(offsetof(uEnemy47, mSpitTimer) == 0x6A78);
    static_assert(offsetof(uEnemy47, mSpitState) == 0x6AA0);
    static_assert(offsetof(uEnemy47, mSpitSub) == 0x6AA4);
    static_assert(offsetof(uEnemy47, mGlobs) == 0x6B10);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
