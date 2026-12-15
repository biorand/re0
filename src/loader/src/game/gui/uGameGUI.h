#pragma once

// prog\game\gui\uGameGUI.cpp

#include <cstdint>

namespace game::gui
{
    /// The game's GUI units' base.
    class uGameGUI
    {
    public:
        /// Plays menu sound id (0x800 decide, 0x801 cancel, 0x802 cursor, 0x805 refused).
        /// @address 0x5EECC0
        static int SC_FXReq(uint32_t id);
    };
}
