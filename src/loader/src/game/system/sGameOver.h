#pragma once

// Our name: the object at *0xDCE11C that starts the game over (see the Co-op wiki page, Damage, grabs and death).

#include "interop/interop.h"

#include <cstdint>

namespace game
{
    class uCharaBase;

    class sGameOver
    {
    public:
        /// Starts the game over for unit (requestPhase(14), cRoomPhaseDead), as the player think does at 0x5037F1.
        /// @address 0x5ADCA0
        void start(uCharaBase* unit, int cause);

        /// The game over.
        /// @address 0xDCE11C
        static inline sGameOver*& instance = interop::ref<sGameOver*>(0xDCE11C);
    };
}
