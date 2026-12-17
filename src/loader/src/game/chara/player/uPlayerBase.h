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

        /// Which player this is: 0 Rebecca (uPlayerRebecca, 0x7EC3F0), 1 Billy (0x67BD40). The base's version is pure
        /// (the subclasses give the number). Our name: the symbol list has none for this slot.
        /// @address vtable +0x100
        int getPlayerType() { return interop::vcall<0x100, &uPlayerBase::getPlayerType>(this); }
    };
}
