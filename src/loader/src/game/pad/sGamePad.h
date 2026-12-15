#pragma once

// prog\game\pad\sGamePad.cpp

#include "game/pad/cPlayerPad.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::pad
{
    /// The game's pads and each player's controls. The same object is read as MT Framework's sPad (pad slots at
    /// +n*0x2CC; see the Co-op wiki page), so sGamePad probably extends it.
    class sGamePad
    {
    public:
        struct Player
        {
            cPlayerPad* mpPad; ///< +0x00, the player's controls.
            uint32_t _04;
        };

        /// Player ch's controls (a dummy while a door loads).
        /// @address 0x600630
        cPlayerPad* getPlayerPad(int ch);

        uint8_t _00[0xBCD];
        /// +0xBCD, 1 while the player plays on a gamepad, 0 on the keyboard (inferred: the GUI's button prompts
        /// read it, 0x5F1AA1 and others; uEnemyBase::getLeverCheckConutBias weighs a struggle more on a gamepad).
        uint8_t mPadInput;
        uint8_t _BCE[0xC24 - 0xBCE];
        /// +0xC24, the controls of players 1 and 2. getPlayerPad (0x600630) reads these, but hands out a dummy
        /// (+0xC34) while a door loads.
        Player mPlayers[2];

        /// The game's pads.
        /// @address 0xE2D7C8
        static inline sGamePad*& mpInstance = interop::ref<sGamePad*>(0xE2D7C8);
    };
    static_assert(offsetof(sGamePad, mPadInput) == 0xBCD);
    static_assert(offsetof(sGamePad, mPlayers) == 0xC24);
    static_assert(sizeof(sGamePad::Player) == 8);
}
