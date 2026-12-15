#pragma once

// prog\game\chara\enemy\uEnemy35.cpp

#include "game/chara/enemy/uEnemyBase.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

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
    };
}
