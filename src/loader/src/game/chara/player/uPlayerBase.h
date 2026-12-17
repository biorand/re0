#pragma once

// prog\game\chara\player\uPlayerBase.cpp

#include "game/chara/player/think/cPlayerThink.h"
#include "game/chara/uCharaBase.h"
#include "interop/interop.h"

#include <cstdint>

namespace game::chara
{
    /// A player character (uPlayerRebecca, the Billy class at vtable 0xCCF5A0, the demo players).
    /// @address vtable 0xCCF150
    class uPlayerBase : public uCharaBase
    {
    public:
        /// The player's think (+0x67B8).
        /// @address 0x533930
        cPlayerThink* getThink();

        /// Which player it is: 0 Rebecca (uPlayerRebecca, 0x7EC3F0), 1 Billy (0x67BD40); pure in uPlayerBase. Our
        /// name.
        /// @address vtable +0x100
        int getPlayerType() { return interop::vcall<0x100, &uPlayerBase::getPlayerType>(this); }
    };
}
