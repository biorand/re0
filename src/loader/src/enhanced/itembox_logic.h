#pragma once

// Item box logic, independent of the game process so that it can be unit tested
// (test/itembox_test.cpp). itembox.cpp connects it to the game.
//
// The box is one list of slots shared by both characters. The inventory screen shows six of them
// at a time in the place of the partner's bag (the "view"), starting at an even slot (`Top()`),
// so a row of the view is always a row of the box. Scrolling moves the view by one row.
//
// Slot rules, the same as a character's bag: a two-slot item starts at an even slot and its second
// slot holds the filler item kFiller (180). Organize() puts the box into that form and closes gaps.
//
// Save data (see the Item Box wiki page): the game's data0.bin is kVanillaSaveSize bytes. After it
// come "IBOX" and kSaveSlots blocks of { u32 count; count x { i32 id; i32 count; } }, the layout of
// descawed's re0box, so a save works with either mod. Bytes after the IBOX block are kept as they
// are, for a later chunk of our own.

#include "x86emit.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace enhanced::itembox
{
    inline constexpr int kViewSlots = 6;
    inline constexpr int32_t kFiller = 180;
    inline constexpr int kSaveSlots = 20;
    inline constexpr size_t kVanillaSaveSize = 2337008;
    inline constexpr uint8_t kMagic[4] = {'I', 'B', 'O', 'X'};
    // Sanity limit for one slot's box when reading a save; the box never gets near it in play.
    inline constexpr uint32_t kMaxSavedItems = 4096;
    // The save file the hooks change. Other files read or written through the same code are left alone.
    inline constexpr const char* kSaveFileName = "data0.bin";

    struct Item
    {
        int32_t id = 0;
        int32_t count = 0;

        bool Empty() const { return id == 0; }
        // An item the game knows (1-179, or the filler 180) with a count that isn't negative.
        bool IsValid() const { return id >= 1 && id <= kFiller && count >= 0; }
        bool IsFiller() const { return id == kFiller; }
        friend bool operator==(const Item& a, const Item& b) { return a.id == b.id && a.count == b.count; }
    };
    static_assert(sizeof(Item) == 8);

    // A character's bag in sItem (0x40 bytes). The box view has the same layout so the game can use
    // it in place of the partner's bag.
    struct Bag
    {
        int32_t header = 0;
        Item items[kViewSlots] = {};
        Item personal = {};
        int32_t equipped = -1;
    };
    static_assert(sizeof(Bag) == 0x40);

    // The nine ids the game treats as two slots wide (0xCE20C8 has the eight real ones; 12 is an
    // unused weapon id that is flagged as well).
    inline bool IsTwoSlot(int32_t id)
    {
        switch (id)
        {
        case 5:   // Hunting Gun
        case 6:   // Shotgun
        case 7:   // Grenade Launcher (grenades)
        case 8:   // Grenade Launcher (napalm)
        case 9:   // Grenade Launcher (acid)
        case 11:  // Sub-Machinegun
        case 12:  // unused
        case 23:  // Rocket Launcher
        case 104: // Hookshot
            return true;
        default:
            return false;
        }
    }

    // Whether six slots are in the form the game keeps a bag in: items first, then empty slots;
    // every two-slot item at an even slot followed by the filler, and no other filler.
    inline bool IsTidy(const Item* items, int n)
    {
        bool seenEmpty = false;
        for (int i = 0; i < n; i++)
        {
            const Item& item = items[i];
            if (item.Empty())
            {
                seenEmpty = true;
                continue;
            }
            if (seenEmpty)
                return false;
            if (item.IsFiller())
            {
                if (i == 0 || !IsTwoSlot(items[i - 1].id) || (i - 1) % 2 != 0)
                    return false;
            }
            else if (IsTwoSlot(item.id))
            {
                if (i % 2 != 0 || i + 1 >= n || !items[i + 1].IsFiller())
                    return false;
            }
        }
        return true;
    }

    // Lays out items (in order, ignoring empty slots and fillers) as slots: a two-slot item that
    // would start on an odd slot waits until the next one-slot item has filled that slot. If no
    // one-slot item comes, the last one-slot item before it moves to the end instead. Never leaves
    // a gap.
    inline std::vector<Item> Layout(const std::vector<Item>& source)
    {
        std::vector<Item> out;
        std::vector<Item> waiting; // two-slot items waiting for an even slot
        out.reserve(source.size() + 2);
        auto place = [&](const Item& twoSlot) {
            out.push_back(twoSlot);
            out.push_back(Item{kFiller, 0});
        };
        for (const Item& item : source)
        {
            if (item.Empty() || item.IsFiller())
                continue;
            if (!IsTwoSlot(item.id))
            {
                out.push_back(item);
                if (out.size() % 2 == 0)
                {
                    for (const Item& w : waiting)
                        place(w);
                    waiting.clear();
                }
            }
            else if (out.size() % 2 == 0)
            {
                place(item);
            }
            else
            {
                waiting.push_back(item);
            }
        }
        if (!waiting.empty())
        {
            // out has an odd size, so its last slot is an even one holding a one-slot item.
            Item last = out.back();
            out.pop_back();
            for (const Item& w : waiting)
                place(w);
            out.push_back(last);
        }
        return out;
    }

    class ItemBox
    {
    public:
        bool IsOpen() const { return open_; }
        int Top() const { return top_; }
        const std::vector<Item>& Slots() const { return slots_; }
        Bag& View() { return view_; }
        const Bag& View() const { return view_; }

        // The items in the box, in slot order, without empty slots (fillers included), as saved.
        std::vector<Item> Contents() const
        {
            std::vector<Item> result;
            for (const Item& item : slots_)
                if (!item.Empty())
                    result.push_back(item);
            return result;
        }

        // The items as they are now, the view's change included (without changing the box), as Contents gives them.
        // False while the view isn't tidy (the game is between the steps of an exchange).
        bool LiveContents(std::vector<Item>& out) const
        {
            if (!IsTidy(view_.items, kViewSlots))
                return false;
            std::vector<Item> slots = slots_;
            size_t end = static_cast<size_t>(top_ + kViewSlots);
            if (slots.size() < end)
                slots.resize(end);
            for (int i = 0; i < kViewSlots; i++)
                slots[static_cast<size_t>(top_ + i)] = view_.items[i];
            out.clear();
            for (const Item& item : slots)
                if (!item.Empty())
                    out.push_back(item);
            return true;
        }

        // Replaces the contents (a loaded save or a new game). Closes the box.
        void SetContents(const std::vector<Item>& items)
        {
            open_ = false;
            slots_ = items;
            Organize();
            top_ = 0;
            FillView();
        }

        void Open()
        {
            Organize();
            open_ = true;
            top_ = 0;
            FillView();
        }

        void Close()
        {
            SyncFromView(); // a change the game made since the last organize pass
            open_ = false;
            Organize();
            top_ = 0;
            FillView();
        }

        // Puts the slots into the game's form (see Layout) and drops trailing empty slots.
        void Organize() { slots_ = Layout(slots_); }

        // The largest top slot: the row of the last item, so that the view can always reach it and
        // the empty slots after it. Not past the end: the box isn't circular.
        int MaxTop() const
        {
            int last = -1;
            for (int i = 0; i < static_cast<int>(slots_.size()); i++)
                if (!slots_[i].Empty())
                    last = i;
            return last < 0 ? 0 : last & ~1;
        }

        // Moves the view by rows (negative is up). Returns false if it can't move.
        bool Scroll(int rows)
        {
            SyncFromView(); // take a change in the view before it is replaced
            int top = std::clamp(top_ + rows * 2, 0, MaxTop());
            if (top == top_)
                return false;
            top_ = top;
            FillView();
            return true;
        }

        // Copies the box slots at Top() into the view.
        void FillView()
        {
            for (int i = 0; i < kViewSlots; i++)
            {
                size_t s = static_cast<size_t>(top_ + i);
                view_.items[i] = s < slots_.size() ? slots_[s] : Item{};
            }
        }

        // After the game has changed the view (an exchange, then its organize pass), copies the view
        // back into the box. While the game is between steps the view isn't tidy; then nothing
        // happens and the next call picks the change up. Returns whether it copied.
        bool SyncFromView()
        {
            if (!IsTidy(view_.items, kViewSlots))
                return false;
            size_t end = static_cast<size_t>(top_ + kViewSlots);
            if (slots_.size() < end)
                slots_.resize(end);
            for (int i = 0; i < kViewSlots; i++)
                slots_[static_cast<size_t>(top_ + i)] = view_.items[i];
            Organize();
            top_ = std::min(top_, MaxTop());
            FillView();
            return true;
        }

        // Before the player puts a two-slot item into the box at view slot `cursor`: makes sure the
        // view has two free slots in one row after the item at the cursor is taken out, so the game
        // can place it. The rows after the cursor's row move down, out of the view; nothing leaves the
        // box. If the cursor is on the last row, the view first scrolls down a row: the new cursor
        // slot is returned (the caller moves the game's cursor). Returns cursor if nothing changed.
        int MakeRoomForTwoSlot(int cursor)
        {
            if (cursor < 0 || cursor >= kViewSlots)
                return cursor;
            const Item& at = view_.items[cursor];
            // Swapping with a two-slot item: same size, the game handles it.
            if (IsTwoSlot(at.id) || at.IsFiller())
                return cursor;
            if (FreeRowAfterTaking(cursor))
                return cursor;

            int row = cursor / 2;
            if (row == kViewSlots / 2 - 1)
            {
                // No row below the cursor's in the view: show the cursor's row one row higher.
                top_ += 2;
                cursor -= 2;
                row--;
            }
            size_t insertAt = static_cast<size_t>(top_ + (row + 1) * 2);
            if (slots_.size() < insertAt)
                slots_.resize(insertAt);
            slots_.insert(slots_.begin() + static_cast<std::ptrdiff_t>(insertAt), 2, Item{});
            FillView();
            return cursor;
        }

    private:
        // True if, with the item at cursor removed, some even slot of the view and the slot after
        // it are both free.
        bool FreeRowAfterTaking(int cursor) const
        {
            for (int i = 0; i < kViewSlots; i += 2)
            {
                bool a = view_.items[i].Empty() || i == cursor;
                bool b = view_.items[i + 1].Empty() || i + 1 == cursor;
                if (a && b)
                    return true;
            }
            return false;
        }

        bool open_ = false;
        int top_ = 0;
        std::vector<Item> slots_;
        Bag view_;
    };

    // The item boxes of the 20 save slots, and whatever followed them in data0.bin.
    struct SaveBoxes
    {
        std::array<std::vector<Item>, kSaveSlots> slots;
        // Bytes after the IBOX block (or, with no valid IBOX block, everything after the vanilla
        // data), written back unchanged.
        std::vector<uint8_t> trailing;

        void Clear()
        {
            for (auto& s : slots)
                s.clear();
            trailing.clear();
        }
    };

    enum class ParseResult
    {
        NoBoxData,  // the file is the vanilla size (or smaller): no box was ever saved
        Ok,         // IBOX block read
        Invalid,    // something follows the vanilla data, but not a valid IBOX block
    };

    inline uint32_t ReadU32(const uint8_t* p)
    {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }

    inline void WriteU32(std::vector<uint8_t>& out, uint32_t v)
    {
        out.push_back(static_cast<uint8_t>(v));
        out.push_back(static_cast<uint8_t>(v >> 8));
        out.push_back(static_cast<uint8_t>(v >> 16));
        out.push_back(static_cast<uint8_t>(v >> 24));
    }

    // Reads the data after the vanilla save (tail = file + kVanillaSaveSize). On Invalid, `out`
    // has no boxes and keeps the whole tail in `trailing`.
    inline ParseResult ParseTail(const uint8_t* tail, size_t size, SaveBoxes& out)
    {
        out.Clear();
        if (size == 0)
            return ParseResult::NoBoxData;
        auto invalid = [&] {
            out.Clear();
            out.trailing.assign(tail, tail + size);
            return ParseResult::Invalid;
        };
        if (size < sizeof(kMagic) || std::memcmp(tail, kMagic, sizeof(kMagic)) != 0)
            return invalid();
        size_t pos = sizeof(kMagic);
        for (auto& slot : out.slots)
        {
            if (size - pos < 4)
                return invalid();
            uint32_t count = ReadU32(tail + pos);
            pos += 4;
            if (count > kMaxSavedItems || (size - pos) / 8 < count)
                return invalid();
            slot.resize(count);
            for (uint32_t i = 0; i < count; i++)
            {
                slot[i].id = static_cast<int32_t>(ReadU32(tail + pos));
                slot[i].count = static_cast<int32_t>(ReadU32(tail + pos + 4));
                pos += 8;
            }
        }
        out.trailing.assign(tail + pos, tail + size);
        return ParseResult::Ok;
    }

    // The IBOX block followed by the trailing bytes.
    inline std::vector<uint8_t> WriteTail(const SaveBoxes& boxes)
    {
        std::vector<uint8_t> out(kMagic, kMagic + sizeof(kMagic));
        for (const auto& slot : boxes.slots)
        {
            WriteU32(out, static_cast<uint32_t>(slot.size()));
            for (const Item& item : slot)
            {
                WriteU32(out, static_cast<uint32_t>(item.id));
                WriteU32(out, static_cast<uint32_t>(item.count));
            }
        }
        out.insert(out.end(), boxes.trailing.begin(), boxes.trailing.end());
        return out;
    }
    // Drops items the game doesn't know (a damaged or foreign save) so they never reach the bag code.
    // Returns how many were dropped.
    inline size_t DropInvalidItems(std::vector<Item>& items)
    {
        size_t before = items.size();
        items.erase(std::remove_if(items.begin(), items.end(), [](const Item& item) { return !item.IsValid(); }),
                    items.end());
        return before - items.size();
    }

    inline bool EqualsIgnoreCase(std::string_view a, std::string_view b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); i++)
        {
            auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
            if (lower(a[i]) != lower(b[i]))
                return false;
        }
        return true;
    }

    // Whether a file read or written through the save code is data0.bin (the name may have a path).
    inline bool IsSaveFile(const char* name)
    {
        if (name == nullptr)
            return false;
        std::string_view s(name);
        size_t slash = s.find_last_of("/\\");
        if (slash != std::string_view::npos)
            s = s.substr(slash + 1);
        return EqualsIgnoreCase(s, kSaveFileName);
    }

    // --- Settings (mod.ini) -------------------------------------------------------------------------

    enum class Mode
    {
        None,
        Typewriter, // the box at the typewriters
        Box,        // item boxes in the typewriter rooms
    };

    struct Settings
    {
        Mode mode = Mode::None;
        bool allowLeave = false;
        std::vector<std::string> errors; // one line each, for the log
    };

    // 0/1, false/true, no/yes, off/on (any case).
    inline bool ParseBool(std::string_view value, bool& out)
    {
        for (const char* s : {"1", "true", "yes", "on"})
            if (EqualsIgnoreCase(value, s))
                return out = true, true;
        for (const char* s : {"0", "false", "no", "off"})
            if (EqualsIgnoreCase(value, s))
                return out = false, true;
        return false;
    }

    // Parses the item box settings (mod.ini lines): `key=value` lines; other keys are ignored; blank lines and lines starting with #, ; or [ are skipped.
    // A bad item_box value means none (the box off), a bad allow_leave value means 0 (Leave off),
    // whatever came before it.
    inline Settings ParseSettings(std::string_view text)
    {
        auto trim = [](std::string_view s) {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
                s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
                s.remove_suffix(1);
            return s;
        };
        Settings settings;
        while (!text.empty())
        {
            size_t end = text.find_first_of("\r\n");
            std::string_view line = trim(text.substr(0, end));
            text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
            if (line.empty() || line.front() == '#' || line.front() == ';' || line.front() == '[')
                continue;
            size_t eq = line.find('=');
            if (eq == std::string_view::npos)
                continue;
            std::string_view key = trim(line.substr(0, eq));
            std::string_view value = trim(line.substr(eq + 1));
            if (EqualsIgnoreCase(key, "item_box"))
            {
                if (EqualsIgnoreCase(value, "typewriter"))
                    settings.mode = Mode::Typewriter;
                else if (EqualsIgnoreCase(value, "box"))
                    settings.mode = Mode::Box;
                else
                {
                    settings.mode = Mode::None;
                    if (!EqualsIgnoreCase(value, "none"))
                        settings.errors.push_back("unknown item_box '" + std::string(value) +
                                                  "' (expected none, typewriter or box); none");
                }
            }
            else if (EqualsIgnoreCase(key, "allow_leave"))
            {
                if (!ParseBool(value, settings.allowLeave))
                {
                    settings.allowLeave = false;
                    settings.errors.push_back("unknown allow_leave '" + std::string(value) + "' (expected 0 or 1); 0");
                }
            }
        }
        return settings;
    }

    // --- Save data decisions ------------------------------------------------------------------------

    enum class TailMode
    {
        Passthrough, // write back what followed the vanilla data, unchanged
        Boxes,       // write an IBOX block from the boxes
    };

    // What to do with data0.bin after it was read (size bytes at file).
    struct ReadOutcome
    {
        TailMode tailMode = TailMode::Passthrough;
        ParseResult result = ParseResult::NoBoxData;
        size_t gameSize = 0; // the size the game sees: never more than the vanilla data
    };

    // The read side of the save hooks. With the box on (Typewriter or Box), an IBOX block is read into `saves`; if what
    // follows the vanilla data is not one, it is kept and boxes are not written (Passthrough). With the
    // box off, whatever follows is kept as it is, so a box saved with a box mod survives a mod without one.
    inline ReadOutcome ReadSave(Mode mode, const uint8_t* file, size_t size, SaveBoxes& saves)
    {
        ReadOutcome outcome;
        outcome.gameSize = size;
        if (file == nullptr || size <= kVanillaSaveSize)
        {
            saves.Clear();
            outcome.tailMode = mode != Mode::None ? TailMode::Boxes : TailMode::Passthrough;
            return outcome;
        }
        outcome.gameSize = kVanillaSaveSize;
        const uint8_t* tail = file + kVanillaSaveSize;
        size_t tailSize = size - kVanillaSaveSize;
        if (mode == Mode::None)
        {
            saves.Clear();
            saves.trailing.assign(tail, tail + tailSize);
            outcome.tailMode = TailMode::Passthrough;
            return outcome;
        }
        outcome.result = ParseTail(tail, tailSize, saves);
        outcome.tailMode = outcome.result == ParseResult::Invalid ? TailMode::Passthrough : TailMode::Boxes;
        return outcome;
    }

    // The bytes to write after the vanilla data (none: write the game's data unchanged).
    inline std::vector<uint8_t> TailToWrite(TailMode mode, const SaveBoxes& saves)
    {
        return mode == TailMode::Boxes ? WriteTail(saves) : saves.trailing;
    }

    // Whether the write hook adds a tail to this write: data0.bin with exactly the vanilla data.
    inline bool IsVanillaSaveWrite(const char* name, const void* data, int64_t size)
    {
        return data != nullptr && size == static_cast<int64_t>(kVanillaSaveSize) && IsSaveFile(name);
    }

    // The Box mode fallback without the item box hooks (itembox.cpp, InstallBoxSavePointFallback): the
    // typewriter's Yes path at 0x57AE02 starts `push ebx; mov bl, [esp+0xF]` (the save point the script
    // gave), and a jmp there runs this thunk. It replays the two instructions, clears the box flag 0x80
    // in bl (`and bl, 0x7F`) and jumps back to `back` (0x57AE07), so the game saves the room's own
    // typewriter id.
    inline constexpr uint8_t kYesSavePointCode[5] = {0x53, 0x8A, 0x5C, 0x24, 0x0F};
    inline void EmitBoxSavePointMask(enhanced::x86::Emitter& e, uintptr_t back)
    {
        e.Bytes(kYesSavePointCode, sizeof(kYesSavePointCode));
        const uint8_t mask[] = {0x80, 0xE3, 0x7F}; // and bl, 0x7F
        e.Bytes(mask, sizeof(mask));
        e.Jmp(back);
    }
}
