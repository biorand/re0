#pragma once

// prog\game\pad\cPlayerPad.cpp. The class name is a guess: the folder has a cPlayerPad, and this is the player's
// controls (see the Co-op wiki page). The Switch build's sGamePad::getPlayerPad returns a cPlayerPad*.

#include "interop/interop.h"

namespace game::pad
{
    /// A player's controls, as the game asks them: each slot asks the pad scheme and the keyboard keymap and ORs the
    /// answers (0x5FE3E0 sets it up). sGamePad hands them out.
    /// @address vtable 0xCE55E0
    class cPlayerPad
    {
    public:
        /// Whether Action is held. What a door trigger asks (cEventCheck::trig_SCAN_DOOR, cond 31, 0x566790).
        /// @address vtable +0x44
        bool action() { return interop::vcall<0x44, &cPlayerPad::action>(this); }
    };
}
