#pragma once

#include "itembox_logic.h"

#include <vector>

// The RE1HD-style box list (biorand/re0#133): RE1HD's other_box GUI, shown beside the inventory while
// the box is open. See itemboxscreen.cpp.
namespace biorand::itemboxscreen
{
    // The list's rows: one per item in the box, in slot order (no fillers, no empty slots).
    struct Row
    {
        int id;
        int count;
        int slot; // the item's (first) box slot
    };

    inline constexpr int kRows = 8; // rows on a page

    // The row of the item at box slot `slot` (either slot of a two-slot item); rows.size() for a slot
    // after the last item (the "empty" row, where a deposit goes).
    inline int RowOfSlot(const std::vector<Row>& rows, int slot)
    {
        for (size_t i = 0; i < rows.size(); i++)
        {
            const Row& r = rows[i];
            if (r.slot == slot || (r.slot + 1 == slot && biorand::itembox::IsTwoSlot(r.id)) || r.slot > slot)
                return static_cast<int>(i);
        }
        return static_cast<int>(rows.size());
    }

    // Whether the list works: false once it failed (it is then off for the session).
    bool Available();

    // Creates the list's GUI unit. Called where the inventory manager creates its own units (adding a
    // unit to a move line from inside that line's move hangs the game).
    void __cdecl CreateUnit();

    // Shows the list with rows (the whole box). viewTop is the box slot at the top of the inventory's
    // box window; cursor, if not null, is that window's cursor (0-5), read every frame while shown to
    // highlight its item and turn to its page.
    void Show(const std::vector<Row>& rows, int viewTop, const volatile int* cursor);

    // Hides the list.
    void Hide();
}
