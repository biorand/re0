#pragma once

// The box list's rows and page turns (biorand/re0#133), independent of the game process so that they
// can be unit tested (test/itembox_test.cpp). itemboxscreen.cpp draws them, itembox.cpp turns pages.

#include "itembox_logic.h"

#include <algorithm>
#include <vector>

namespace biorand::itemboxscreen
{
    using biorand::itembox::Item;
    using biorand::itembox::kViewSlots;

    // The list's rows: one per item in the box, in slot order (no fillers, no empty slots).
    struct Row
    {
        int id;
        int count;
        int slot; // the item's (first) box slot
    };

    inline constexpr int kRows = 8; // rows on a page

    // The rows of the box's slots, with view (the box window's kViewSlots slots, if not null) laid over
    // slots top to top + kViewSlots - 1: the game changes the window before the box takes the change in.
    inline std::vector<Row> RowsOf(const std::vector<Item>& slots, int top, const Item* view)
    {
        std::vector<Row> rows;
        int end = static_cast<int>(slots.size());
        if (view != nullptr)
            end = std::max(end, top + kViewSlots);
        for (int i = 0; i < end; i++)
        {
            const Item& item = view != nullptr && i >= top && i < top + kViewSlots
                                   ? view[i - top]
                                   : (i < static_cast<int>(slots.size()) ? slots[static_cast<size_t>(i)] : Item{});
            if (!item.Empty() && !item.IsFiller())
                rows.push_back({item.id, item.count, i});
        }
        return rows;
    }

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

    // Where a page turn puts the box window: its top slot and the cursor in it.
    struct PageTurn
    {
        int top;
        int cursor;
    };

    // Left / right in the list (pages -1 / 1): the item a page (kRows rows) up or down from the one at
    // box slot top + cursor, clamped to the first item and the empty row after the last. rows are the
    // box's (organized: the box window at an even top, two-slot items at even slots). The window's top
    // is the target's row of slots, at most that of the last item (ItemBox::MaxTop). Returns false
    // when the cursor stays.
    inline bool TurnPage(const std::vector<Row>& rows, int top, int cursor, int pages, PageTurn& out)
    {
        int count = static_cast<int>(rows.size());
        int row = RowOfSlot(rows, top + cursor);
        int target = std::clamp(row + pages * kRows, 0, count);
        if (target == row)
            return false;
        int end = count == 0 ? 0 : rows.back().slot + (biorand::itembox::IsTwoSlot(rows.back().id) ? 2 : 1);
        int slot = target < count ? rows[static_cast<size_t>(target)].slot : end;
        int maxTop = count == 0 ? 0 : (end - 1) & ~1;
        out.top = std::min(slot & ~1, maxTop);
        out.cursor = std::clamp(slot - out.top, 0, kViewSlots - 1);
        return true;
    }
}
