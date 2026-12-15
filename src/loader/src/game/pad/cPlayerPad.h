#pragma once

// prog\game\pad\cPlayerPad.cpp. The class name is a guess: the folder has a cPlayerPad, and this is the player's
// controls (see the Co-op wiki page).

#include "interop/interop.h"

namespace game::pad
{
    /// A player's controls, as the game asks them: each slot asks the pad scheme and the keyboard keymap and ORs the
    /// answers (constructor 0x5FE3E0). sGamePad hands them out.
    /// @address vtable 0xCE55E0
    class cPlayerPad
    {
    public:
        /// Whether Action is held. What a door trigger asks (cond 31, 0x566790).
        /// @address vtable +0x44
        bool action() { return interop::vcall<0x44, &cPlayerPad::action>(this); }

        /// Whether Action was pressed this frame (0x563F40).
        /// @address vtable +0x48
        bool actionPressed() { return interop::vcall<0x48, &cPlayerPad::actionPressed>(this); }

        /// Whether the switch-character button was pressed this frame (0x5FF9A0: the pad scheme's or the keymap's).
        /// cRoomPhaseMain::move asks it for the zap (0x609358); +0x50 is the partner command's (0x609520).
        /// @address vtable +0x4C
        bool changeCharacterPressed() { return interop::vcall<0x4C, &cPlayerPad::changeCharacterPressed>(this); }

        /// Whether the map button was pressed this frame (0x5FF8F0; cRoomPhaseMain::move opens the map, 0x609298).
        /// @address vtable +0x88
        bool mapPressed() { return interop::vcall<0x88, &cPlayerPad::mapPressed>(this); }

        /// Whether the inventory button was pressed this frame (0x5FF940; cRoomPhaseMain::move opens the inventory,
        /// 0x60920E).
        /// @address vtable +0x8C
        bool inventoryPressed() { return interop::vcall<0x8C, &cPlayerPad::inventoryPressed>(this); }
    };
}
