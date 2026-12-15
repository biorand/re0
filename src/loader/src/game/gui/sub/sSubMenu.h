#pragma once

// prog\game\gui\sub\sSubMenu.cpp

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The inventory screen and what it opens (its update 0x5D8040).
    class sSubMenu
    {
    public:
        uint8_t _00[0x2C];
        int32_t mMode; ///< +0x2C, 6 the inventory, 7 after a command (fade), 8 its map, 9 its second command's screen, 0xB / 0xC exit, 13 closed.

        /// The inventory screen.
        /// @address 0xDCEBD0
        static inline sSubMenu*& m_instance = interop::ref<sSubMenu*>(0xDCEBD0);
    };
    static_assert(offsetof(sSubMenu, mMode) == 0x2C);
}
