#pragma once

// prog\game\system\sGameOver.cpp: the path is a guess (its namespace is game::gui). The object at *0xDCE11C that
// starts the game over (see the Co-op wiki page, Damage, grabs and death).

#include "interop/interop.h"

#include <cstdint>

namespace game::chara
{
    class uCharaBase;
}

namespace game::gui
{
    class sGameOver
    {
    public:
        /// Starts the game over for unit (sRoomControl::pushPhase(14), cRoomPhaseDead), as the player think does at
        /// 0x5037F1.
        /// @address 0x5ADCA0
        void initGameOver(chara::uCharaBase* unit, int cause);

        /// The game over.
        /// @address 0xDCE11C
        static inline sGameOver*& m_instance = interop::ref<sGameOver*>(0xDCE11C);
    };
}
