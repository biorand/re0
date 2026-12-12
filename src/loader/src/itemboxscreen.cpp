// The RE1HD-style box list (biorand/re0#133).
//
// RE1HD (bhd.exe) draws its item box list with the GUI file id\e_rom\common\gui\sub\other_box: eight
// rows of icon, name and count, a page label and a page arrow on each side. RE0 has the same GUI engine
// (every object class the list uses exists in RE0), so the mod ships that file, converted by the
// generator (ItemBoxList.cs: RE0's version number and RE0's font as font 0), and this file shows it with
// a GUI unit of our own over the inventory's box window while the box is open. The list shows the box's
// items a page (8) at a time, highlights the one under the box window's cursor, and follows that cursor
// to its page; itembox.cpp remaps the direction keys so that up and down go one item and left and right
// a page. Addresses are for the Jan 28 2025 build (Item Box Screen wiki page).
//
// The unit is a uGUICommonBG_Black (the game's smallest GUI unit: the base class and nothing else)
// with a copy of its vtable, in which two slots are ours:
//  * move (slot 8, every frame while the unit moves): the base move (it loads the requested
//    resources), then the rows are written if they, the cursor or the page changed. The rows are the
//    box's slots from the last Show(), with the box window's slots read live (a change the game makes
//    there shows once it held for two frames: the window is written while the move runs);
//  * on loaded (slot 55): binds the loaded rGUI to the unit, as the game's units do.
// It is registered like the inventory's own units (inventory manager, 0x5D7C60), and shown and hidden
// with the same unit flags the inventory uses for them (0xC00 at +0x0C).

#include "itemboxscreen.h"

#include "guard.h"
#include "log.h"

#include <windows.h>

#include <intrin.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <iterator>
#include <mutex>

namespace
{
    using biorand::itembox::Item;
    using biorand::itembox::kViewSlots;
    using biorand::itemboxscreen::Row;

    // --- Game addresses (Jan 28 2025) --------------------------------------------------------------

    constexpr uintptr_t kNewBgBlack = 0x5A0AB0;        // uGUICommonBG_Black* (): DTI newInstance
    constexpr uintptr_t kBgBlackVtable = 0xCD97F0;     // its vtable, 56 slots
    constexpr int kVtableSlots = 56;
    constexpr int kSlotMove = 8;                       // void __thiscall(unit): every frame while shown
    constexpr int kSlotLoaded = 55;                    // void __thiscall(unit): resources ready
    constexpr int kSlotSetSequence = 41;               // bool __thiscall(unit, sequence*, bool)
    constexpr int kSlotOpen = 26;                      // void __thiscall(unit, bool): opens the bound GUI

    constexpr uintptr_t kUnitSystem = 0xE2D434;        // the unit manager the inventory registers with
    constexpr uintptr_t kRegisterUnit = 0x652AD0;      // void __thiscall(mgr, unit)
    constexpr uintptr_t kAddUnit = 0x726EC0;           // void __thiscall(mgr, line, unit, 0, 0)
    constexpr int kGuiLine = 0x16;                     // the inventory's units' move line

    constexpr uintptr_t kRequestResource = 0x5EECF0;   // void __thiscall(unit, const Request*)
    constexpr uintptr_t kLoadedResource = 0x5EF550;    // void* __thiscall(unit, int index)
    constexpr uintptr_t kSetPriority = 0x5F0570;       // void __thiscall(unit, uint32)
    constexpr uintptr_t kSetGui = 0x5F05E0;            // void __thiscall(unit, rGUI*, uint32 hash, int)
    constexpr uintptr_t kGetInstance = 0x5EF150;       // cGUIInst* __thiscall(unit, int index)
    constexpr uintptr_t kGetChild = 0x5EF240;          // cGUIObj* __thiscall(unit, cGUIInst*, int index)
    constexpr uintptr_t kFindSequence = 0x883880;      // sequence* __thiscall(unit, int id)
    constexpr uintptr_t kSetObjectMessage = 0x5F0170;  // void __thiscall(unit, cGUIObj*, file, index)
    constexpr uintptr_t kSetMessageText = 0x893F80;    // void __thiscall(cGUIObjMessage*, const char*, int)
    constexpr uintptr_t kSetTextureIndex = 0x894C00;   // void __thiscall(cGUIObjTexture*, int texture id)
    constexpr uintptr_t kSetTextureRect = 0x894C60;    // void __thiscall(cGUIObjTexture*, const float[4]): "mTextureRect"
    constexpr uintptr_t kSetColor = 0x893810;          // void __thiscall(cGUIObjMessage*, const uint32_t*): "Color", +0xC4
    constexpr uintptr_t kSwapGuiTexture = 0x885D40;    // rTexture* __thiscall(rGUI*, int id, rTexture*)
    constexpr uintptr_t kInventoryManager = 0xDCEBD0;
    constexpr uintptr_t kItemIcon = 0x5D79B0;          // rTexture* __thiscall(inventory manager, item id)
    // The inventory menu's state (+0x294; the switch at 0x5E1E8E): 7 runs the partner's bag's cursor
    // (0x5E3B74), i.e. the cursor is in the box window.
    constexpr int kMenuStateBoxWindow = 7;
    constexpr uintptr_t kCountColor = 0x4DC9C0;        // u32 __stdcall(item id): 0xRRGGBBAA, 0 = the bag shows no count
    constexpr uintptr_t kAddRef = 0x71BE40;            // __thiscall(resource)
    constexpr uintptr_t kRelease = 0x71C1E0;           // __thiscall(resource)

    constexpr uintptr_t kGuiDti = 0xE2E8DC;            // rGUI
    constexpr uintptr_t kSetInstanceX = 0x880610;      // void __thiscall(cGUIInst*, float): "PosX", +0xA0
    constexpr uintptr_t kSetInstanceY = 0x880640;      // void __thiscall(cGUIInst*, float): "PosY", +0xA4
    constexpr uintptr_t kSetInstanceVisible = 0x5F0030; // void __thiscall(unit, cGUIInst*, bool) (instances only)
    constexpr size_t kInstanceX = 0xA0;
    constexpr size_t kInstanceY = 0xA4;

    constexpr size_t kUnitFlags = 0x0C;
    constexpr uint32_t kUnitShown = 0xC00;             // moves and draws
    constexpr size_t kUnitGui = 0xF0;                  // rGUI*
    constexpr size_t kResourceFlags = 0x50;            // bit 0: loaded

    constexpr int kMessageItemName = 2;                // sGUIMessage file: message_item_name (index = item id)

    // A little above the inventory (uGUISubMenu sets 0x2625A00).
    constexpr uint32_t kPriority = 0x2625A10;

    // other_box (RE1HD). Its header hash, given when binding it.
    constexpr const char* kGuiPath = "id\\e_rom\\common\\gui\\sub\\other_box";
    constexpr uint32_t kGuiHash = 0x5407BA04;
    using biorand::itemboxscreen::kRows;
    // The unit's instances (kGetInstance takes the index in the file's instance table): i_black,
    // i_panel01, i_cursor_l, i_panel02, i_panel03, i_cursor_r, i_panel04, Null. Each i_panel is an
    // instance of the a_panel animation, whose objects (kGetChild takes the index in the animation)
    // are a_panel, bg, txt_page, txt_item_name01-08, then icon_itemNN and txt_item_numNN in turn.
    constexpr int kPanelInstance = 1;
    constexpr int kPageObject = 2;
    constexpr int kNameObject[kRows] = {3, 4, 5, 6, 7, 8, 9, 10};
    constexpr int kIconObject[kRows] = {11, 13, 15, 17, 19, 21, 23, 25};
    constexpr int kCountObject[kRows] = {12, 14, 16, 18, 20, 22, 24, 26};
    // Texture ids the icons are drawn with: icon01..icon08.
    constexpr int kIconTexture[kRows] = {7, 6, 5, 4, 3, 12, 11, 10};
    constexpr int kSequenceStart = 1;

    // RE0's item icons are 100x80 (200x80 for a two-slot item); the file's icon objects use 128x104
    // pixels of RE1HD's icon textures. A zero rect draws nothing: the icon of an empty row.
    constexpr float kIconRect[4] = {0.0f, 0.0f, 100.0f, 80.0f};
    constexpr float kTwoSlotIconRect[4] = {0.0f, 0.0f, 200.0f, 80.0f};
    constexpr float kNoIconRect[4] = {0.0f, 0.0f, 0.0f, 0.0f};

    // Name colours (0xAABBGGRR): the item under the cursor, items in the inventory's box window, the
    // others.
    constexpr uint32_t kColorCursor = 0xFF5AD2FF;
    constexpr uint32_t kColorInView = 0xFFFFFFFF;
    constexpr uint32_t kColorOther = 0xFF9A9A9A;

    // The list's instances and how far they move left. The file centres the panel on the 1280x720
    // screen (PosX 640); the inventory's box window is on the left, so the panel goes over it and leaves
    // the player's bag on the right in view. The sequences animate the panel's position, so it is set
    // again every frame.
    constexpr int kMovedInstances[] = {1, 2, 3, 4, 5, 6}; // i_panel01, i_cursor_l, i_panel02-03, i_cursor_r, i_panel04
    constexpr float kShiftX = -182.0f;
    constexpr float kShiftY = -16.0f; // clear of the inventory's message bar
    float s_baseX[std::size(kMovedInstances)];
    float s_baseY[std::size(kMovedInstances)];
    constexpr int kArrowLeft = 2;  // i_cursor_l: shown when there is a page before
    constexpr int kArrowRight = 5; // i_cursor_r: shown when there is a page after

    struct Request
    {
        uintptr_t dti;
        const char* path;
        uint32_t a;
        uint32_t b;
    };

    // --- State -------------------------------------------------------------------------------------

    void* s_unit;
    void* s_vtable[kVtableSlots];
    uintptr_t s_baseMove;
    std::atomic<bool> s_bound;  // the rGUI is bound (on a worker thread)
    bool s_started;             // the start sequence was played
    std::atomic<bool> s_shown;
    std::atomic<bool> s_failed; // something went wrong: never try again this session

    // What the box shows, set by Show() on the game's main thread and read by the unit's move, which
    // runs on a worker thread: under s_mutex. Never held while game code runs under a guard (a fault
    // there would skip the unlock).
    struct Input
    {
        std::vector<Item> slots;
        int viewTop = 0;
        Item view[kViewSlots] = {};                // the box window as it was at Show()
        const volatile Item* liveView = nullptr; // the box window, read every frame
        const volatile int* cursor = nullptr;
        const volatile int* menuState = nullptr;
        bool changed = false;
        bool restart = false; // shown again: play the start sequence
    };
    std::mutex s_mutex;
    Input s_input;

    // Move thread only.
    std::vector<Item> s_slots;
    int s_viewTop;
    Item s_view[kViewSlots];   // the box window the rows have
    Item s_pending[kViewSlots]; // a change seen in the live window, not yet in the rows
    bool s_hasPending;
    const volatile Item* s_liveView;
    const volatile int* s_cursor;
    const volatile int* s_menuState;
    std::vector<Row> s_rows;
    int s_page = -1;
    int s_highlight = -1;

    template <typename T>
    T& At(void* base, size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<uint8_t*>(base) + offset);
    }

    void* GetInstance(int index)
    {
        return reinterpret_cast<void*(__thiscall*)(void*, int)>(kGetInstance)(s_unit, index);
    }

    void* GetChild(void* instance, int index)
    {
        if (instance == nullptr)
            return nullptr;
        return reinterpret_cast<void*(__thiscall*)(void*, void*, int)>(kGetChild)(s_unit, instance, index);
    }

    void SetText(void* obj, const char* text)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, const char*, int)>(kSetMessageText)(obj, text,
                                                                                         static_cast<int>(std::strlen(text)));
    }

    void SetItemName(void* obj, int id)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, void*, int, int)>(kSetObjectMessage)(s_unit, obj, kMessageItemName, id);
    }

    // Puts the item's icon into the row's texture. Returns false if there is none (the row's texture
    // still has the last one).
    bool SetIcon(int row, int id)
    {
        void* gui = At<void*>(s_unit, kUnitGui);
        void* inventory = *reinterpret_cast<void**>(kInventoryManager);
        if (gui == nullptr || inventory == nullptr)
            return false;
        void* tex = reinterpret_cast<void*(__thiscall*)(void*, int)>(kItemIcon)(inventory, id);
        if (tex == nullptr)
            return false;
        reinterpret_cast<void(__thiscall*)(void*)>(kAddRef)(tex);
        void* old = reinterpret_cast<void*(__thiscall*)(void*, int, void*)>(kSwapGuiTexture)(gui, kIconTexture[row], tex);
        if (old != nullptr)
            reinterpret_cast<void(__thiscall*)(void*)>(kRelease)(old);
        return true;
    }

    // The instances' positions as the file has them (once bound, before the first move).
    void ReadPositions()
    {
        for (size_t i = 0; i < std::size(kMovedInstances); i++)
        {
            void* inst = GetInstance(kMovedInstances[i]);
            s_baseX[i] = inst != nullptr ? At<float>(inst, kInstanceX) : 0.0f;
            s_baseY[i] = inst != nullptr ? At<float>(inst, kInstanceY) : 0.0f;
        }
    }

    void MoveInstances()
    {
        for (size_t i = 0; i < std::size(kMovedInstances); i++)
        {
            void* inst = GetInstance(kMovedInstances[i]);
            if (inst == nullptr)
                continue;
            reinterpret_cast<void(__thiscall*)(void*, float)>(kSetInstanceX)(inst, s_baseX[i] + kShiftX);
            reinterpret_cast<void(__thiscall*)(void*, float)>(kSetInstanceY)(inst, s_baseY[i] + kShiftY);
        }
    }

    void SetIconRect(void* icon, const float* rect)
    {
        if (icon != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetTextureRect)(icon, rect);
    }

    void SetColor(void* obj, uint32_t color)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, const uint32_t*)>(kSetColor)(obj, &color);
    }

    void SetInstanceVisible(int index, bool visible)
    {
        void* inst = GetInstance(index);
        if (inst != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, void*, bool)>(kSetInstanceVisible)(s_unit, inst, visible);
    }

    bool InView(const Row& r)
    {
        return r.slot >= s_viewTop && r.slot < s_viewTop + kViewSlots;
    }

    void WriteRows()
    {
        void* panel = GetInstance(kPanelInstance);
        char text[32];
        int pages = std::max((static_cast<int>(s_rows.size()) + kRows - 1) / kRows, s_page + 1);
        std::snprintf(text, sizeof(text), "PAGE %d / %d", s_page + 1, pages);
        SetText(GetChild(panel, kPageObject), text);
        SetInstanceVisible(kArrowLeft, s_page > 0);
        SetInstanceVisible(kArrowRight, s_page + 1 < pages);
        for (int i = 0; i < kRows; i++)
        {
            int index = s_page * kRows + i;
            void* name = GetChild(panel, kNameObject[i]);
            void* icon = GetChild(panel, kIconObject[i]);
            void* count = GetChild(panel, kCountObject[i]);
            if (index >= static_cast<int>(s_rows.size()))
            {
                // The cursor on an empty slot (after the last item): a deposit goes here.
                bool empty = index == s_highlight;
                SetText(name, empty ? "- - -" : "");
                if (empty)
                    SetColor(name, kColorCursor);
                SetText(count, "");
                SetIconRect(icon, kNoIconRect);
                continue;
            }
            const Row& r = s_rows[static_cast<size_t>(index)];
            SetItemName(name, r.id);
            SetColor(name, index == s_highlight ? kColorCursor : InView(r) ? kColorInView : kColorOther);
            if (icon != nullptr)
                reinterpret_cast<void(__thiscall*)(void*, int)>(kSetTextureIndex)(icon, kIconTexture[i]);
            bool hasIcon = SetIcon(i, r.id);
            SetIconRect(icon, !hasIcon ? kNoIconRect : biorand::itembox::IsTwoSlot(r.id) ? kTwoSlotIconRect : kIconRect);
            // The count as the bag shows it: in the item's count colour, none where that is 0.
            uint32_t color = reinterpret_cast<uint32_t(__stdcall*)(int)>(kCountColor)(r.id);
            SetText(count, color != 0 ? biorand::itemboxscreen::CountText(r.id, r.count).c_str() : "");
            if (color != 0)
                SetColor(count, biorand::itemboxscreen::RgbaToAbgr(color));
        }
    }

    // Takes a change the game made in the box window into the rows once it has held for two frames
    // (the main thread writes the window while this runs). Returns whether the rows changed.
    bool FollowLiveView()
    {
        if (s_liveView == nullptr)
            return false;
        Item live[kViewSlots];
        for (int i = 0; i < kViewSlots; i++)
        {
            live[i].id = s_liveView[i].id;
            live[i].count = s_liveView[i].count;
        }
        if (std::equal(live, live + kViewSlots, s_view))
        {
            s_hasPending = false;
            return false;
        }
        if (!s_hasPending || !std::equal(live, live + kViewSlots, s_pending))
        {
            std::copy(live, live + kViewSlots, s_pending);
            s_hasPending = true;
            return false;
        }
        std::copy(live, live + kViewSlots, s_view);
        s_hasPending = false;
        s_rows = biorand::itemboxscreen::RowsOf(s_slots, s_viewTop, s_view);
        return true;
    }

    struct Cursor
    {
        int slot = -1;         // the box window's cursor (0-5), or -1 if there is none
        bool inWindow = false; // the cursor is in the box window (not the player's bag or a command list)
    };

    // The box window's cursor. Only state 7 moves it, so elsewhere it is where the box window's cursor
    // was last. Read under a guard of its own: the menu outlives the list today, but a fault here
    // shouldn't turn the list off.
    Cursor ReadCursor()
    {
        const volatile int* cursor = s_cursor;
        const volatile int* state = s_menuState;
        Cursor c;
        if (cursor != nullptr && !biorand::Guarded([&] {
                c.slot = *cursor;
                c.inWindow = state == nullptr || *state == kMenuStateBoxWindow;
            }))
            c = {};
        if (c.slot < 0 || c.slot >= kViewSlots)
            c = {};
        return c;
    }

    void Update(bool changed)
    {
        if (!s_bound || !s_shown)
            return;
        bool dirty = changed;
        if (FollowLiveView())
            dirty = true;
        if (!s_started)
        {
            void* seq = reinterpret_cast<void*(__thiscall*)(void*, int)>(kFindSequence)(s_unit, kSequenceStart);
            auto set = reinterpret_cast<bool(__thiscall*)(void*, void*, bool)>(s_vtable[kSlotSetSequence]);
            if (seq != nullptr)
                set(s_unit, seq, true);
            s_started = true;
            dirty = true;
        }
        // The page: the cursor's (a hole's is the next item's) in every state, so it stays put while the
        // player's bag or a command list has the focus; else the first item's in the box window. The
        // highlight only while the cursor is in the box window.
        Cursor cursor = ReadCursor();
        int slot = s_viewTop + (cursor.slot >= 0 ? cursor.slot : 0);
        int highlight = cursor.inWindow ? biorand::itemboxscreen::HighlightRow(s_rows, slot) : -1;
        int page = biorand::itemboxscreen::RowOfSlot(s_rows, slot) / kRows;
        if (highlight != s_highlight || page != s_page)
        {
            s_highlight = highlight;
            s_page = page;
            dirty = true;
        }
        if (dirty)
            WriteRows();
        MoveInstances();
    }

    // --- Vtable slots -------------------------------------------------------------------------------

    void SetShown(bool shown);

    void __fastcall Unit_Move(void* self, void* /*edx*/)
    {
        reinterpret_cast<void(__thiscall*)(void*)>(s_baseMove)(self);
        if (self != s_unit || s_failed)
            return;
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_input.changed)
            {
                s_slots = s_input.slots;
                s_viewTop = s_input.viewTop;
                std::copy(s_input.view, s_input.view + kViewSlots, s_view);
                s_hasPending = false;
                s_liveView = s_input.liveView;
                s_cursor = s_input.cursor;
                s_menuState = s_input.menuState;
                if (s_input.restart)
                    s_started = false;
                s_input.changed = false;
                s_input.restart = false;
                changed = true;
            }
        }
        if (changed) // before Update: it does nothing until the GUI is bound
            s_rows = biorand::itemboxscreen::RowsOf(s_slots, s_viewTop, s_view);
        DWORD code = 0;
        if (!biorand::Guarded([changed] { Update(changed); }, &code))
        {
            s_failed = true;
            biorand::Log("itembox screen: error: exception 0x%08lX while drawing the list; it is off for this session", code);
            // Don't leave a half-drawn list on the screen.
            biorand::Guarded([] { SetShown(false); });
        }
    }

    void __fastcall Unit_Loaded(void* self, void* /*edx*/)
    {
        if (self != s_unit)
            return;
        DWORD code = 0;
        bool ok = biorand::Guarded(
            [] {
                void* gui = reinterpret_cast<void*(__thiscall*)(void*, int)>(kLoadedResource)(s_unit, 0);
                if (gui == nullptr || (At<uint32_t>(gui, kResourceFlags) & 1) == 0)
                {
                    biorand::Log("itembox screen: error: %s did not load", kGuiPath);
                    s_failed = true;
                    return;
                }
                reinterpret_cast<void(__thiscall*)(void*, void*, uint32_t, int)>(kSetGui)(s_unit, gui, kGuiHash, 0);
                // As uGUICommonBG_Black does (0x5A0B43).
                reinterpret_cast<void(__thiscall*)(void*, bool)>(s_vtable[kSlotOpen])(s_unit, true);
                ReadPositions();
                s_bound = true;
                biorand::Log("itembox screen: %s loaded", kGuiPath);
            },
            &code);
        if (!ok)
        {
            s_failed = true;
            biorand::Log("itembox screen: error: exception 0x%08lX binding %s", code, kGuiPath);
        }
    }

    bool Create()
    {
        auto base = reinterpret_cast<void* const*>(kBgBlackVtable);
        std::memcpy(s_vtable, base, sizeof(s_vtable));
        s_baseMove = reinterpret_cast<uintptr_t>(base[kSlotMove]);
        s_vtable[kSlotMove] = reinterpret_cast<void*>(&Unit_Move);
        s_vtable[kSlotLoaded] = reinterpret_cast<void*>(&Unit_Loaded);

        void* unit = reinterpret_cast<void*(__cdecl*)()>(kNewBgBlack)();
        if (unit == nullptr)
            return false;
        *reinterpret_cast<void***>(unit) = s_vtable;
        s_unit = unit;

        static const Request request = {kGuiDti, kGuiPath, 0, 0};
        reinterpret_cast<void(__thiscall*)(void*, const Request*)>(kRequestResource)(unit, &request);
        reinterpret_cast<void(__thiscall*)(void*, uint32_t)>(kSetPriority)(unit, kPriority);

        At<uint32_t>(unit, kUnitFlags) |= 0x2000;
        void* system = *reinterpret_cast<void**>(kUnitSystem);
        reinterpret_cast<void(__thiscall*)(void*, void*)>(kRegisterUnit)(system, unit);
        reinterpret_cast<void(__thiscall*)(void*, int, void*, int, int)>(kAddUnit)(system, kGuiLine, unit, 0, 0);
        At<uint32_t>(unit, kUnitFlags) &= ~kUnitShown;
        biorand::Log("itembox screen: unit created at %p", unit);
        return true;
    }

    void SetShown(bool shown)
    {
        if (s_unit == nullptr)
            return;
        // Atomic: the failure path runs on the unit's worker thread.
        auto flags = reinterpret_cast<volatile long*>(&At<uint32_t>(s_unit, kUnitFlags));
        if (shown)
            _InterlockedOr(flags, static_cast<long>(kUnitShown));
        else
            _InterlockedAnd(flags, ~static_cast<long>(kUnitShown));
        s_shown = shown;
    }
}

namespace biorand::itemboxscreen
{
    bool Available()
    {
        return s_bound && !s_failed;
    }

    void __cdecl CreateUnit()
    {
        if (s_failed || s_unit != nullptr)
            return;
        DWORD code = 0;
        bool created = false;
        bool ok = Guarded([&] { created = Create(); }, &code);
        if (!ok || !created)
        {
            s_failed = true;
            Log("itembox screen: error: could not create the GUI unit (exception 0x%08lX)", code);
        }
    }

    void Show(const std::vector<Item>& slots, int viewTop, const Item* view, const volatile int* cursor,
              const volatile int* menuState)
    {
        if (s_failed || s_unit == nullptr)
            return;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_input.slots = slots;
            s_input.viewTop = viewTop;
            for (int i = 0; i < kViewSlots; i++)
                s_input.view[i] = view != nullptr ? view[i] : Item{};
            s_input.liveView = view;
            s_input.cursor = cursor;
            s_input.menuState = menuState;
            s_input.changed = true;
            if (!s_shown)
                s_input.restart = true;
        }
        Guarded([] { SetShown(true); });
        // The move thread may have failed (and hidden the list) after the check above: hide it again.
        // It sets s_failed before it hides, so one of the two hides comes after this show.
        if (s_failed)
            Guarded([] { SetShown(false); });
    }

    void Hide()
    {
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_input.liveView = nullptr;
            s_input.menuState = nullptr;
            s_input.cursor = nullptr;
            s_input.changed = true;
        }
        Guarded([] { SetShown(false); });
    }
}
