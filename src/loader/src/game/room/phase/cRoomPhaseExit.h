#pragma once

// prog\game\room\phase\cRoomPhaseExit.cpp: the path is a guess (next to cRoomPhaseManager).

#include "interop/interop.h"

namespace game::room
{
    class cRoomPhaseManager;

    /// Room phase 0x17: leaves the game. Pushed over the dead phase (14) by the game over once "You are dead" is over
    /// (sGameOver::youAreDeadUpdate, 0x5AE79C, after 0xDCC131 = 1 and a fade to black), and set as the next phase by
    /// the script op GoReset (0x56DF2B) and the ending (0x57F575).
    /// @address vtable 0xCE6AA0
    class cRoomPhaseExit
    {
    public:
        /// Each frame (vtable +0x1C): sArea::jump to aLeechHunterStartup in the Leech Hunter (game-state +0xC == 1),
        /// else to aTitle when 0xDCC131 is 1 (the title then opens at its main menu), else to 0xDCC07C.
        /// @address 0x608820
        void move(cRoomPhaseManager* manager);
    };
}
