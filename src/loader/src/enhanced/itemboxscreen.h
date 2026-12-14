#pragma once

#include "itembox_list.h"

#include <vector>

// The RE1HD-style box list (biorand/re0#133): RE1HD's other_box GUI, shown over the inventory's box
// window while the box is open. See itemboxscreen.cpp.
namespace enhanced::itemboxscreen
{
    // Whether the list is up: its GUI is loaded and bound and nothing failed (it is then off for the
    // session).
    bool Available();

    // Creates the list's GUI unit. Called where the inventory manager creates its own units (adding a
    // unit to a move line from inside that line's move hangs the game).
    void __cdecl CreateUnit();

    // Shows the list of the box's slots, whose box window (the view) is at top slot viewTop. view is
    // the window's kViewSlots items, read every frame while shown to take changes the game makes there;
    // cursor, if not null, is the window's cursor (0-5), read every frame to highlight its item and turn
    // to its page; menuState, if not null, the inventory menu's state (+0x294), read with it: the item
    // is highlighted only while the cursor is in the box window.
    void Show(const std::vector<Item>& slots, int viewTop, const Item* view, const volatile int* cursor,
              const volatile int* menuState);

    // Hides the list.
    void Hide();
}
