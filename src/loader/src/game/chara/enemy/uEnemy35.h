#pragma once

// prog\game\chara\enemy\uEnemy35.cpp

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
    /// The small bat (chara type 0x35; ch00, and the Infected Bat's summons in ch01). Its routines are
    /// all empty (0x9E2AC0): its update flies it itself, so the five routine thunks never see it.
    /// @address vtable 0xCC0458
    class uEnemy35 : public uEnemyBase
    {
    public:
        /// uEnemy35's vtable: what a unit's first word is.
        static constexpr uintptr_t kVtable = 0xCC0458;
        /// What its vtable +0xA4 holds: update below.
        static constexpr uintptr_t kUpdate = 0x46CFF0;

        /// Its update (vtable +0xA4, hides uCharaBase::onUpdate): the flight and the attacks.
        /// @address 0x46CFF0
        void onUpdate();

        /// Puts it to sleep: mBatFlags & kSleeping, routine 1 sub 5 step 4, the dead statuses, life -1, +0xC & 0x800 off.
        /// @address 0x46D9C0
        void smallBatDead();
        /// Wakes a sleeping bat at `pos` (the Infected Bat's routines call it): mBatFlags & kSleeping off, routine 1/0,
        /// draw bit +0xC & 0x800 on, the dead statuses off, life 10000.
        /// @address 0x46DA40
        void smallBatRevive(const float* pos);

        uint8_t _6A10[0x6A18 - 0x6A10];
        uint32_t mBatFlags; ///< +0x6A18
        static constexpr uint32_t kSleeping = 2;
    };
    static_assert(offsetof(uEnemy35, mBatFlags) == 0x6A18);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
