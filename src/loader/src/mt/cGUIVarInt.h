#pragma once

// The path is a guess: an MT Framework GUI class.

#include "interop/interop.h"

#include <cstdint>

namespace mt
{
    /// A GUI variable (an int). The title menu's (uGUITitle::mpMenu) picks its animation sequence: 0 normal, 1 the
    /// cursor arrives, 2 selected, 3 the cursor leaves (inferred from use; 0x5F0620 sets it), 0x0B the menu's own.
    class cGUIVarInt
    {
    public:
        /// Sets the value; force (restart) plays its sequence again even when it is already set.
        /// @address 0x881860
        void set(int value, bool force);
    };
}
