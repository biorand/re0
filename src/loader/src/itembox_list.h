#pragma once

// The box list's rows and page turns (biorand/re0#133), independent of the game process so that they
// can be unit tested (test/itembox_test.cpp). itemboxscreen.cpp draws them, itembox.cpp turns pages.

#include "itembox_logic.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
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

    // The row to highlight for the box window's cursor at box slot `slot`: the item's (either slot of a
    // two-slot item), rows.size() for the empty slots after the last item (the empty row, where a
    // deposit goes), -1 for a hole between items (MakeRoomForTwoSlot leaves two; the organize pass
    // closes them), which has no row.
    inline int HighlightRow(const std::vector<Row>& rows, int slot)
    {
        int row = RowOfSlot(rows, slot);
        if (row >= static_cast<int>(rows.size()))
            return row;
        const Row& r = rows[static_cast<size_t>(row)];
        bool onItem = r.slot == slot || (r.slot + 1 == slot && biorand::itembox::IsTwoSlot(r.id));
        return onItem ? row : -1;
    }

    struct PageView
    {
        int page;      // the list's page (kRows rows each)
        int highlight; // the highlighted row, or -1
    };

    // The list's page and highlight for the box window at box slot `top` with its cursor at `cursor`
    // (0-5, or -1 for none). The page is the cursor's row's in every state, so it stays put while the
    // player's bag or a command list has the focus; with no cursor, the window's first slot's. The
    // highlight only while the cursor is in the box window (`inWindow`). With exactly 8, 16, ... items
    // the empty row (where a deposit goes) is on a page of its own: a full page has no room for it.
    inline PageView PageOf(const std::vector<Row>& rows, int top, int cursor, bool inWindow)
    {
        int slot = top + (cursor >= 0 ? cursor : 0);
        return {RowOfSlot(rows, slot) / kRows, inWindow && cursor >= 0 ? HighlightRow(rows, slot) : -1};
    }

    // An item's count as the game's bag shows it (0x5DC090), for an item whose count the bag shows (its
    // count colour, 0x4DC9C0, is not 0): 0xFFFF is infinite; the sub-machinegun (11), its ammo (40) and
    // the unused id 12 (two-slot like the sub-machinegun) show a percentage of 300 rounds, rounded up
    // as the game does it, in single precision; others the number.
    inline std::string CountText(int id, int count)
    {
        if (count == 0xFFFF)
            return "\xE2\x88\x9E"; // U+221E, UTF-8
        char text[16];
        if (id == 11 || id == 12 || id == 40)
        {
            float f = static_cast<float>(count) * std::bit_cast<float>(0x3B5A740Eu); // 1/300 (0xCBFB30)
            f *= 100.0f;                                                                // 0xCBA728
            int percent = static_cast<int>(static_cast<float>(std::ceil(static_cast<double>(f))));
            std::snprintf(text, sizeof(text), "%d%%", percent);
        }
        else
        {
            std::snprintf(text, sizeof(text), "%d", count);
        }
        return text;
    }

    // Count colours: the game's are 0xRRGGBBAA, a message's Color is 0xAABBGGRR.
    inline uint32_t RgbaToAbgr(uint32_t rgba)
    {
        return (rgba & 0xFF) << 24 | ((rgba >> 8) & 0xFF) << 16 | ((rgba >> 16) & 0xFF) << 8 | rgba >> 24;
    }

    // The direction keys in the box window while the list is up (the partner bag's handler, 0x5E3BC5).
    inline constexpr uint32_t kKeyUp = 0x10010;
    inline constexpr uint32_t kKeyDown = 0x40040;
    inline constexpr uint32_t kKeyLeft = 0x80080;
    inline constexpr uint32_t kKeyRight = 0x20020;

    struct ListKeys
    {
        uint32_t keys; // what the game's handler sees
        int pages;     // a page turn to do: -1, 0 or 1
    };

    // The list has one column: up and down go one item, as left and right do in the game's two-column
    // bag (which scroll the box at its first and last slots), and left and right turn a page. Down
    // stops at the empty row after the last item (cursor at box slot `slot`): the empty slots after
    // it are all that row.
    inline ListKeys RemapListKeys(uint32_t keys, const std::vector<Row>& rows, int slot)
    {
        uint32_t out = keys & ~(kKeyUp | kKeyDown | kKeyLeft | kKeyRight);
        if (keys & kKeyUp)
            return {out | kKeyLeft, 0};
        if (keys & kKeyDown)
            return {RowOfSlot(rows, slot) >= static_cast<int>(rows.size()) ? out : out | kKeyRight, 0};
        if (keys & (kKeyLeft | kKeyRight))
            return {out, (keys & kKeyLeft) ? -1 : 1};
        return {keys, 0};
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
