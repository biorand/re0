#pragma once

// prog\game\gui\sub\sSubMenu.cpp

#include "game/gui/option/uOptionManager.h"
#include "game/gui/map/uMapManager.h"
#include "game/gui/sub/uGUISubMenu.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The inventory screen and what it opens (its update 0x5D8040).
    class sSubMenu
    {
    public:
        uint8_t _00[0x28];
        /// +0x28, a pickup asked for: SubPict_Ready_Get (0x5D75D0; the think's Action at an item, 0x500DAD crouching,
        /// 0x5063D7 standing, or a script) sets it with the item in mpGUI->mpPickupItem; cRoomPhaseMain::move reads that
        /// item (0x60905F) and opens the item screen (phase 5).
        uint8_t mPickupRequest;
        uint8_t _29[0x2C - 0x29];
        /// +0x2C, 6 the inventory, 7 after a command (fade), 8 its map, 9 its Options (isOption 0x5D7E80), 0xB / 0xC exit,
        /// 13 closed.
        int32_t mMode;
        uint8_t _30[0x60 - 0x30];
        uGUISubMenu* mpGUI; ///< +0x60
        uMapManager* mpMap; ///< +0x64, the map.
        /// +0x68, the in-game Options (initialize 0x5D7D9A makes it, with mInGame set, on move line 22): the status
        /// screen's Options starts it (0x5D84F5, mode 9) and waits for isEnd (0x5D855C).
        uOptionManager* mpOption;

        /// The inventory screen.
        /// @address 0xDCEBD0
        static inline sSubMenu*& m_instance = interop::ref<sSubMenu*>(0xDCEBD0);
    };
    static_assert(offsetof(sSubMenu, mPickupRequest) == 0x28);
    static_assert(offsetof(sSubMenu, mMode) == 0x2C);
    static_assert(offsetof(sSubMenu, mpGUI) == 0x60);
    static_assert(offsetof(sSubMenu, mpOption) == 0x68);
}
