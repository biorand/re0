#pragma once

// prog\game\pad\sGamePad.cpp

#include "game/pad/cPlayerPad.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::pad
{
    /// The game's pads and each player's controls. It extends MT Framework's sPad (pad slots at +n*0x2CC; see the
    /// Co-op wiki page): the game's only sPad is this one.
    class sGamePad
    {
    public:
        struct Player
        {
            cPlayerPad* mpPad; ///< +0x00, the player's controls.
            uint32_t _04;
        };

        uint8_t _00[0xC24];
        /// +0xC24, the controls of players 1 and 2. getPlayerPad (0x600630) reads these, but hands out a dummy
        /// (+0xC34) while a door loads.
        Player mPlayers[2];

        /// The game's pads: sPad::mpInstance.
        /// @address 0xE2D7C8
        static inline sGamePad*& mpInstance = interop::ref<sGamePad*>(0xE2D7C8);
    };
    static_assert(offsetof(sGamePad, mPlayers) == 0xC24);
    static_assert(sizeof(sGamePad::Player) == 8);
}
