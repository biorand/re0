#pragma once

// prog\game\chara\enemy\uEnemy30.cpp

#include "game/chara/enemy/uEnemyBase.h"

#include <cstdint>

namespace game::chara
{
    /// The Lurker (chara type 0x30, the giant frog).
    /// @address vtable 0xCBFBC8
    class uEnemy30 : public uEnemyBase
    {
    public:
        static constexpr int kType = 0x30;
        /// One-shot effects of its routine (callEffect, the handle dropped): routineTurn's two.
        static constexpr uintptr_t kRoutineSpawns[] = {0x44E904, 0x44E9A1};

        /// A counted reference to a unit, as the Lurker keeps its target (+0x6DF4) and passes it by value. The
        /// callee releases its copy.
        struct UnitRef
        {
            uint32_t _00[3];
            uCharaBase* mpUnit; ///< +0x0C
        };

        /// Its swallow is routine 1 sub 7 (0x44F590). In steps 2..4 it turns itself and its target toward each
        /// other every frame by up to this many radians (vtable +0xE4 on both, 0x44F6A7 and 0x44F6C9).
        static constexpr float kSwallowTurn = 0.17453293f;
        static constexpr int kSwallowRoutine = 1, kSwallowSub = 7;

        /// Moves target forward by distance (frame-delta scaled, through its collision move, in steps no longer
        /// than its stage sphere): how the Lurker reels in a swallowed player. Sub 7 step 2 pulls its target 7
        /// a frame toward itself (the target faces it) while its motion frame is under 32 and the tongue tip
        /// (+0x6DD0) is out of reach (0x44FB2E), then goes on to step 3; sub 5 moves each player by 3 (0x44F029,
        /// 0x44F07B). __thiscall, ret 0x14.
        /// @address 0x4554C0
        void pull(UnitRef target, float distance);
        static constexpr uintptr_t kPull = 0x4554C0;
        static constexpr uintptr_t kPullCalls[] = {0x44F029, 0x44F07B, 0x44FB2E};
    };
    static_assert(sizeof(uEnemy30::UnitRef) == 0x10);
}
