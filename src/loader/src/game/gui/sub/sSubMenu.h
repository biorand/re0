#pragma once

// prog\game\gui\sub\sSubMenu.cpp

#include "game/gui/option/uOptionManager.h"
#include "game/gui/sub/uGUISubMenu.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    class rTexture;
}

namespace game::gui
{
    /// The inventory screen and what it opens (its update 0x5D8040).
    class sSubMenu
    {
    public:
        /// The icon of item id (a texture the screen keeps loaded; take a reference to keep it).
        /// @address 0x5D79B0
        mt::rTexture* getItemTexture(int id);

        /// Whether the screen was opened to pick up an item (mMenuType 1 or 2): the item (uGUISubMenu::mPickupItemId)
        /// isn't in the bag yet. Our name.
        /// @address 0x5DCA80
        bool isItemGetMenu();

        uint8_t _00[0x25];
        /// +0x25, 1: cancels the inventory's current step, as the cancel button does (set by the pause menu's Back
        /// and others).
        uint8_t mCancel;
        uint8_t _26[0x28 - 0x26];
        /// +0x28, a pickup asked for: SubPict_Ready_Get (0x5D75D0; the think's Action at an item, 0x500DAD crouching,
        /// 0x5063D7 standing, or a script) sets it with the item in mpGUI->mpPickupItem; cRoomPhaseMain::move reads
        /// that item (0x60905F) and opens the item screen (phase 5).
        uint8_t mPickupRequest;
        uint8_t _29[0x2C - 0x29];
        /// +0x2C, 6 the inventory, 7 after a command (fade), 8 its map, 9 its Options (isOption 0x5D7E80),
        /// 0xB / 0xC exit, 13 closed.
        int32_t mMode;
        /// +0x30, what the screen was opened for: 0 the status screen, 1 and 2 an item pickup (isItemGetMenu), 3 an
        /// event that asks for an item (the cursor's item goes to mSelectedItem; the commands are off but Exit).
        int32_t mMenuType;
        uint8_t _34[0x38 - 0x34];
        int32_t mSelectedItem;   ///< +0x38, mMenuType 3: the item picked (its id)
        int32_t mSelectedAmount; ///< +0x3C, and its amount
        uint8_t _40[0x60 - 0x40];
        uGUISubMenu* mpGUI; ///< +0x60, the inventory's GUI (the bags, the item window)
        void* mpMap;        ///< +0x64, the map (uMapManager)
        /// +0x68, the in-game Options (initialize 0x5D7D9A makes it, with mInGame set, on move line 22): the status
        /// screen's Options starts it (0x5D84F5, mode 9) and waits for isEnd (0x5D855C).
        uOptionManager* mpOption;

        /// The inventory screen.
        /// @address 0xDCEBD0
        static inline sSubMenu*& m_instance = interop::ref<sSubMenu*>(0xDCEBD0);
    };
    static_assert(offsetof(sSubMenu, mCancel) == 0x25);
    static_assert(offsetof(sSubMenu, mPickupRequest) == 0x28);
    static_assert(offsetof(sSubMenu, mMenuType) == 0x30);
    static_assert(offsetof(sSubMenu, mSelectedItem) == 0x38);
    static_assert(offsetof(sSubMenu, mSelectedAmount) == 0x3C);
    static_assert(offsetof(sSubMenu, mMode) == 0x2C);
    static_assert(offsetof(sSubMenu, mpGUI) == 0x60);
    static_assert(offsetof(sSubMenu, mpMap) == 0x64);
    static_assert(offsetof(sSubMenu, mpOption) == 0x68);
}
