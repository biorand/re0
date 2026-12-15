#pragma once

// prog\game\gui\sub\uGUISubMenu.cpp

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    class uItem;
}

namespace game::gui
{
    /// The inventory's GUI (sSubMenu +0x60): the bags, the partner's window and both characters' condition.
    class uGUISubMenu
    {
    public:
        /// Sets both characters' condition display (the ECG's sequence from sSubMenu's condition of the life:
        /// 0x5DC900, and the poison state) and shows or hides the partner's. Only at the screen's start (0x5E7E25),
        /// after an item was used (0x5E330F) and after a character change (0x5E6188): the game is paused in a menu.
        /// Each setting is a cGUIInstAnimation::setSequenceId (0x880C70), which does nothing when it is the same.
        /// @address 0x5E7C30
        void setupPlayerStatus();

        /// Whether the parts setupPlayerStatus sets exist: not in the first frames of the first opening (the GUI still
        /// loads; seen in game: null for ~80 ms of the join's item-get screen).
        bool statusReady() const
        {
            return mpMainStatus != nullptr && mpSubStatus != nullptr && mpMainCondition != nullptr && mpSubCondition != nullptr &&
                   mpSubWindow != nullptr;
        }

        uint8_t _00[0x38C];
        /// +0x38C, the floor item the item screen offers (setupPickupItem 0x5E7C00, from sSubMenu::SubPict_Ready_Get);
        /// the screen's take deletes it (sItemPut::DeleteItem) and clears this (0x5D7950, 0x5E67A5).
        chara::uItem* mpPickupItem;
        uint8_t _390[0x408 - 0x390];
        // The condition display's parts (cGUIInstAnimation*, setupPlayerStatus).
        void* mpMainStatus;    ///< +0x408, the controlled character's (sPlayer::getMain) poison / costume state
        void* mpSubStatus;     ///< +0x40C, the partner's (sPlayer::getSub)
        void* mpMainCondition; ///< +0x410, the controlled character's ECG (its sequence: the condition)
        void* mpSubCondition;  ///< +0x414, the partner's
        uint8_t _418[0x434 - 0x418];
        void* mpSubWindow;     ///< +0x434, the partner's window (shown with a partner, hidden on the item screen)
    };
    static_assert(offsetof(uGUISubMenu, mpPickupItem) == 0x38C);
    static_assert(offsetof(uGUISubMenu, mpMainStatus) == 0x408);
    static_assert(offsetof(uGUISubMenu, mpSubCondition) == 0x414);
    static_assert(offsetof(uGUISubMenu, mpSubWindow) == 0x434);
}
