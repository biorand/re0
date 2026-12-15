#pragma once

// sGameUnit: the exe has no path for it; the folder is a guess, next to prog\game\unit\uGameModel.cpp.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::unit
{
    /// Runs the units: 32 move lines a frame (vtable +0x24, 0x652BE0, skips the lines a pause mode stops). Menus
    /// don't stop the main loop; they turn pause modes on (see the Co-op wiki page, M16).
    /// @address vtable 0xCF3BE0
    class sGameUnit
    {
    public:
        /// Turns pause mode on or off. Mode 3 stops every move line but 30 (the join freeze); modes 7 and 8 are
        /// the inventory's and the map's.
        /// @address 0x652CE0
        void setPauseType(int mode, int on);

        uint8_t _00[0x33D8D0];
        uint32_t mPauseModes; ///< +0x33D8D0, the pause modes on (bit n = mode n).

        /// The units.
        /// @address 0xE2D434
        static inline sGameUnit*& mpInstance = interop::ref<sGameUnit*>(0xE2D434);
    };
    static_assert(offsetof(sGameUnit, mPauseModes) == 0x33D8D0);
}
