#pragma once

// Our name: it has no MtDTI name. Filed under MT Framework only because its code (0x65E600) is nearer MT's (MtDTI's
// constructor is 0x67D860) than the game classes we know; that is a guess.

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// A countdown timer, as the title's idle timer (uGUITitle +0x28C).
    class cTimer
    {
    public:
        /// Advances the timer if it is running. True once it has run out, or when it isn't running (mFlags & 1
        /// clear); false while it runs or is paused (mFlags & 4).
        /// @address 0x65E600
        bool update();

        uint8_t _00[0x10]; // +0x04 the time it restarts from, +0x08 the time left (types not known yet)
        uint32_t mFlags;   ///< +0x10, 1 running, 2 expired, 4 paused.
    };
    static_assert(offsetof(cTimer, mFlags) == 0x10);
}
