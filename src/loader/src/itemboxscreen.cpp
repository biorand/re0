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
#include "loader.h"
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
    constexpr uintptr_t kSetObjectX = 0x8942E0;        // void __thiscall(cGUIObj*, float): "PosX", +0x80
    constexpr uintptr_t kSetObjectY = 0x894310;        // void __thiscall(cGUIObj*, float): "PosY", +0x84
    constexpr uintptr_t kSetObjectPriority = 0x894370; // void __thiscall(cGUIObj*, int): "Priority", u16 +0x60
    constexpr uintptr_t kSetObjectVisible = 0x895190;  // void __thiscall(cGUIObj*, bool): "Visible"
    constexpr uintptr_t kSetMessageSize = 0x8949B0;    // void __thiscall(cGUIObjMessage*, const float[2]): "Size", +0xD0
    // cGUIObjTexture virtuals (its properties: 0x88FFC0, 0x88DB30, 0x88EBC0, 0x88FDC0).
    constexpr int kSlotVertexColor = 22;               // void (const uint32_t*): "VertexColor", the four corners +0xB0-0xBC
    constexpr int kSlotTextureSize = 25;               // void (const float[2]): "Size", +0xC0
    constexpr uintptr_t kSetInstanceX = 0x880610;      // void __thiscall(cGUIInst*, float): "PosX", +0xA0
    constexpr uintptr_t kSetInstanceY = 0x880640;      // void __thiscall(cGUIInst*, float): "PosY", +0xA4
    constexpr uintptr_t kSetInstanceVisible = 0x5F0030; // void __thiscall(unit, cGUIInst*, bool) (instances only)
    constexpr uintptr_t kSetInstanceColor = 0x880240;  // void __thiscall(cGUIInst*, const float[4]): "ColorScale", +0x90
    constexpr uintptr_t kSetInstanceSclX = 0x880A20;   // void __thiscall(cGUIInst*, float): "SclX"
    constexpr uintptr_t kSetInstanceSclY = 0x880A50;   // void __thiscall(cGUIInst*, float): "SclY"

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
    using biorand::itemboxscreen::kCursorLine;
    using biorand::itemboxscreen::kVisibleLines;
    // The unit's instances (kGetInstance takes the index in the file's instance table): i_black,
    // i_panel01, i_cursor_l, i_panel02, i_panel03, i_cursor_r, i_panel04, Null. Each i_panel is an
    // instance of the a_panel animation, whose objects (kGetChild takes the index in the animation)
    // are a_panel, bg, txt_page, txt_item_name01-08, then icon_itemNN and txt_item_numNN in turn.
    // An instance draws over the ones after it in the table; within one, Priority orders the objects.
    // Three instances, top to bottom: the names and the band (scaled, Tune::scale), the icons, counts,
    // title and arrows, and the frame (the backdrop, the sheet, the roller and the rail).
    // (i_panel03 draws over i_panel02, which draws under i_panel01.)
    constexpr int kNameInstance = 1;  // i_panel01
    constexpr int kIconInstance = 4;  // i_panel03
    constexpr int kFrameInstance = 3; // i_panel02
    constexpr int kShownInstances[] = {kNameInstance, kIconInstance, kFrameInstance};
    constexpr int kHiddenInstances[] = {2, 5, 6}; // i_cursor_l, i_cursor_r, i_panel04
    constexpr int kBgObject = 1;        // the parent of the texts and icons
    constexpr int kBgShadowObject = 27;
    constexpr int kPageObject = 2;
    constexpr int kNameObjects[8] = {3, 4, 5, 6, 7, 8, 9, 10};
    constexpr int kIconObjects[8] = {11, 13, 15, 17, 19, 21, 23, 25};
    constexpr int kCountObjects[8] = {12, 14, 16, 18, 20, 22, 24, 26};
    // i_panel01: names 1-5; icons 1 and 2 draw the band's rules.
    constexpr int kRuleTopIcon = 0;
    constexpr int kRuleBottomIcon = 1;
    // i_panel03: icons 1-5 (with their counts) the lines' items; 6 the title, 7 and 8 the arrows.
    constexpr int kTitleIcon = 5;
    constexpr int kArrowUpIcon = 6;
    constexpr int kArrowDownIcon = 7;
    // i_panel02: icons 1-5.
    constexpr int kBackdropIcon = 0;
    constexpr int kBackdropStripIcon = 1; // beside the sheet, over the command list, to the bag
    constexpr int kSheetIcon = 2;
    constexpr int kRollerIcon = 3;
    constexpr int kRailIcon = 4;
    constexpr int kFrameIcons = 5;
    // Texture ids the list's icons are drawn with: icon01..icon05 (SetIcon swaps the item's icon in).
    constexpr int kIconTexture[kVisibleLines] = {7, 6, 5, 4, 3};
    // Texture 1 (map_00_ID_HQ in the file) is the generator's 1024x1024 sheet texture, built from
    // RE1HD's sub screen atlas (sub_status_00_ID_HQ) and sub_item_00_ID_HQ: ItemBoxSheet.Build.
    constexpr int kSheetTexture = 1;
    // mTextureRect: left, top, right, bottom, in the texture's pixels.
    constexpr float kSheetRect[4] = {0.0f, 0.0f, 718.0f, 509.0f};
    // Black texels draw transparent: the backdrop is white texels (sub_item's), tinted black.
    constexpr float kWhiteRect[4] = {772.0f, 4.0f, 788.0f, 20.0f};
    constexpr float kRuleRect[4] = {768.0f, 101.0f, 896.0f, 107.0f};
    constexpr float kTitleRect[4] = {769.0f, 131.0f, 921.0f, 154.0f};
    constexpr float kArrowUpRect[4] = {864.0f, 4.0f, 896.0f, 30.0f};
    constexpr float kArrowDownRect[4] = {864.0f, 34.0f, 896.0f, 62.0f};
    constexpr float kRollerRect[4] = {0.0f, 528.0f, 772.0f, 608.0f};
    constexpr float kRailRect[4] = {768.0f, 176.0f, 842.0f, 702.0f};
    constexpr int kSequenceStart = 1;

    // The layout, in the GUI's 1280x720 units (origin top left; 1.25 pixels a unit in a 1600x900
    // window), as RE1HD's. RE1HD draws the sheet 535x397 (its ITEMBOX_TOP, CENTER and BOTTOM areas are
    // x 186-721, y 64-460, the band 229-295): rows 66 units high. The sheet goes over the inventory's
    // left side (the status window, the box window, the partner's panel and the command list), between
    // the tabs and the message bar, on a black backdrop as RE1HD's frame, with RE1HD's title above it.
    // A debug run can change any of it while the game runs (biorand-itembox-layout.ini, LoadTune).
    struct Tune
    {
        float backdrop[4] = {231.0f, 90.0f, 585.0f, 472.0f}; // x, y, w, h
        float strip[4] = {760.0f, 90.0f, 134.0f, 107.0f};    // over the rest of the status window
        float sheet[4] = {248.0f, 128.0f, 512.0f, 380.0f};
        float roller[4] = {240.0f, 506.0f, 540.0f, 50.0f};
        float rail[4] = {762.0f, 128.0f, 40.0f, 380.0f};
        float title[3] = {102.0f, 155.0f, 26.0f};            // y, w, h; centred over the sheet
        float rule[3] = {10.0f, 20.0f, 4.0f};                // the band's rules: left and right insets, height
        float arrowUp[4] = {50.0f, 10.0f, 28.0f, 23.0f};     // from the sheet's right and top, w, h
        float arrowDown[4] = {50.0f, 36.0f, 28.0f, 25.0f};   // from the sheet's right and bottom, w, h
        // The file's font size draws names two thirds as high as RE1HD's. Setting a message's FontSize
        // (0x893C10) breaks the GUI's drawing, so the list's instance is scaled instead, and its
        // objects' places and sizes divided by the scale.
        float scale[1] = {1.45f};
        float name[2] = {8.0f, 24.0f};                       // from the icon column's line, from the sheet's right
        // RE0's item icons are 100x80 (200x80 for a two-slot item).
        float icon[2] = {71.0f, 57.0f};
        float icon2[2] = {100.0f, 40.0f};
        // The icons' mTextureRect (left, top, right, bottom) in the swapped-in item icon. A 100x80 icon
        // maps with its own size, a 200x80 one with the file's texture entry (128x128): (0, 0, 128, 51.2)
        // is all of it (200x80 cut the stock and the magazine off, and repeated the barrel).
        float iconRect[4] = {0.0f, 0.0f, 100.0f, 80.0f};
        float icon2Rect[4] = {0.0f, 0.0f, 128.0f, 51.2f};
        // From the sheet's left and the icon's bottom, w, h. The text is centred in it: a narrow box
        // keeps short counts at the icon's bottom left and long ones ("100%") on the sheet.
        float count[4] = {0.0f, 22.0f, 56.0f, 22.0f};
        // Colours (0xAABBGGRR): the names as RE1HD's, its red cursor rules (176, 99, 77 on its screen),
        // and the sheet as RE1HD draws it, browner than the texture: (0.95, 0.81, 0.78).
        uint32_t colorName = 0xFFD8E8E8;
        uint32_t colorRule = 0xFF4D63B0;
        uint32_t colorSheet = 0xFFC8D0F2;
    };
    Tune s_tune;

    // The sheet texture's rules: the first at y 46, 84 apart; the icon column's line at x 142.
    constexpr float kSheetFirstLine = 46.0f, kSheetLineStep = 84.0f, kSheetColumn = 142.0f;

    constexpr float kNoIconRect[4] = {0.0f, 0.0f, 0.0f, 0.0f};

    // Draw order within an instance (Priority, lower first).
    constexpr int kPriorityBackdrop = 1, kPrioritySheet = 2, kPriorityTitle = 3, kPriorityText = 8, kPriorityTop = 9;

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
    int s_lines[kVisibleLines] = {-2, -2, -2, -2, -2};
    bool s_band;
    bool s_more[2];                  // arrows: more items above / below
    bool s_twoSlot[kVisibleLines];   // a line's item is two-slot (its icon is wider)
    bool s_hasIcon[kVisibleLines];   // a line shows an icon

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

    void SetObjectPos(void* obj, float x, float y)
    {
        if (obj == nullptr)
            return;
        reinterpret_cast<void(__thiscall*)(void*, float)>(kSetObjectX)(obj, x);
        reinterpret_cast<void(__thiscall*)(void*, float)>(kSetObjectY)(obj, y);
    }

    void SetObjectVisible(void* obj, bool visible)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, bool)>(kSetObjectVisible)(obj, visible);
    }

    void SetObjectPriority(void* obj, int priority)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, int)>(kSetObjectPriority)(obj, priority);
    }

    void SetTextureSize(void* obj, float w, float h)
    {
        const float size[2] = {w, h};
        if (obj == nullptr)
            return;
        auto vtable = *reinterpret_cast<void***>(obj);
        reinterpret_cast<void(__thiscall*)(void*, const float*)>(vtable[kSlotTextureSize])(obj, size);
    }

    void SetMessageSize(void* obj, float w, float h)
    {
        const float size[2] = {w, h};
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetMessageSize)(obj, size);
    }

    void SetVertexColor(void* obj, uint32_t color)
    {
        if (obj == nullptr)
            return;
        auto vtable = *reinterpret_cast<void***>(obj);
        reinterpret_cast<void(__thiscall*)(void*, const uint32_t*)>(vtable[kSlotVertexColor])(obj, &color);
    }

    void SetTextureIndex(void* obj, int id)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, int)>(kSetTextureIndex)(obj, id);
    }

    // The page-turn panels (i_panel02-04) are dimmed in the file: the instances draw at full colour.
    void SetInstanceColor(int index)
    {
        static const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        void* inst = GetInstance(index);
        if (inst != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetInstanceColor)(inst, white);
    }

    void SetInstanceScale(int index, float scale)
    {
        void* inst = GetInstance(index);
        if (inst == nullptr)
            return;
        reinterpret_cast<void(__thiscall*)(void*, float)>(kSetInstanceSclX)(inst, scale);
        reinterpret_cast<void(__thiscall*)(void*, float)>(kSetInstanceSclY)(inst, scale);
    }

    void SetInstancePos(int index, float x, float y)
    {
        void* inst = GetInstance(index);
        if (inst == nullptr)
            return;
        reinterpret_cast<void(__thiscall*)(void*, float)>(kSetInstanceX)(inst, x);
        reinterpret_cast<void(__thiscall*)(void*, float)>(kSetInstanceY)(inst, y);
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

    // A texture object drawing `rect` of the sheet texture at `pos` (x, y, w, h).
    void Sprite(void* obj, const float* rect, const float* pos, int priority, float scale = 1.0f)
    {
        SetObjectVisible(obj, true);
        SetTextureIndex(obj, kSheetTexture);
        SetIconRect(obj, rect);
        SetObjectPos(obj, pos[0] / scale, pos[1] / scale);
        SetTextureSize(obj, pos[2] / scale, pos[3] / scale);
        SetObjectPriority(obj, priority);
    }

    float SheetX() { return s_tune.sheet[0]; }
    float SheetY() { return s_tune.sheet[1]; }
    float SheetW() { return s_tune.sheet[2]; }
    float SheetH() { return s_tune.sheet[3]; }
    float LineHeight() { return kSheetLineStep * SheetH() / kSheetRect[3]; }
    float ColumnX() { return SheetX() + kSheetColumn * SheetW() / kSheetRect[2]; }
    float LineY(int line) { return SheetY() + kSheetFirstLine * SheetH() / kSheetRect[3] + LineHeight() * static_cast<float>(line); }

    // --- Live layout (debug) --------------------------------------------------------------------------
    // With biorand-debug.ini, <game>\biorand-itembox-layout.ini sets Tune's values while the game runs:
    // key=v1,v2,... lines (the keys below; colours as 0xAABBGGRR), read again when the file changes.

    struct TuneField
    {
        const char* key;
        float* values;
        int count;
    };

    struct TuneColor
    {
        const char* key;
        uint32_t* value;
    };

    bool s_tuneChanged;     // the names' colour changed: the lines are written again
    FILETIME s_tuneTime;
    int s_tuneFrames;

    void ApplyTuneLine(char* line)
    {
        const TuneField fields[] = {
            {"backdrop", s_tune.backdrop, 4}, {"strip", s_tune.strip, 4}, {"sheet", s_tune.sheet, 4},
            {"roller", s_tune.roller, 4}, {"rail", s_tune.rail, 4},
            {"title", s_tune.title, 3}, {"rule", s_tune.rule, 3}, {"arrow_up", s_tune.arrowUp, 4},
            {"arrow_down", s_tune.arrowDown, 4}, {"scale", s_tune.scale, 1}, {"name", s_tune.name, 2},
            {"icon", s_tune.icon, 2}, {"icon2", s_tune.icon2, 2}, {"count", s_tune.count, 4},
            {"icon_rect", s_tune.iconRect, 4}, {"icon2_rect", s_tune.icon2Rect, 4},
        };
        const TuneColor colors[] = {
            {"color_name", &s_tune.colorName}, {"color_rule", &s_tune.colorRule}, {"color_sheet", &s_tune.colorSheet},
        };
        char* eq = std::strchr(line, '=');
        if (eq == nullptr)
            return;
        *eq = '\0';
        const char* key = line;
        const char* value = eq + 1;
        for (const auto& f : fields)
        {
            if (std::strcmp(key, f.key) != 0)
                continue;
            for (int i = 0; i < f.count && *value != '\0'; i++)
            {
                char* end = nullptr;
                float v = std::strtof(value, &end);
                if (end == value)
                    break;
                f.values[i] = v;
                value = *end == ',' ? end + 1 : end;
            }
            return;
        }
        for (const auto& c : colors)
        {
            if (std::strcmp(key, c.key) == 0)
            {
                *c.value = static_cast<uint32_t>(std::strtoul(value, nullptr, 0));
                s_tuneChanged = true;
                return;
            }
        }
        biorand::Log("itembox screen: layout: unknown key '%s'", key);
    }

    // Every 10 frames: when the file's time changed, start from the defaults and apply it.
    void LoadTune()
    {
        if (!biorand::DebugEnabled() || ++s_tuneFrames < 10)
            return;
        s_tuneFrames = 0;
        wchar_t path[MAX_PATH * 2];
        if (!biorand::FormatPath(path, L"%s\\biorand-itembox-layout.ini", biorand::GameDir()))
            return;
        WIN32_FILE_ATTRIBUTE_DATA info;
        if (!GetFileAttributesExW(path, GetFileExInfoStandard, &info))
            return;
        if (CompareFileTime(&info.ftLastWriteTime, &s_tuneTime) == 0)
            return;
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return;
        char text[8192];
        DWORD read = 0;
        ReadFile(f, text, sizeof(text) - 1, &read, nullptr);
        CloseHandle(f);
        text[read] = '\0';
        s_tuneTime = info.ftLastWriteTime;
        s_tune = Tune{};
        s_tuneChanged = true;
        char* next = nullptr;
        int lines = 0;
        for (char* line = strtok_s(text, "\r\n", &next); line != nullptr; line = strtok_s(nullptr, "\r\n", &next))
        {
            if (line[0] == '\0' || line[0] == '#' || line[0] == ';')
                continue;
            ApplyTuneLine(line);
            lines++;
        }
        biorand::Log("itembox screen: layout from biorand-itembox-layout.ini (%d lines)", lines);
    }

    // Everything but the lines' contents, every frame: the sequences animate the objects.
    void Layout()
    {
        const Tune& t = s_tune;
        for (int index : kHiddenInstances)
            SetInstanceVisible(index, false);
        const float k = t.scale[0] > 0.1f ? t.scale[0] : 1.0f;
        for (int index : kShownInstances)
        {
            SetInstanceVisible(index, true);
            SetInstancePos(index, 0.0f, 0.0f);
            SetInstanceColor(index);
            SetInstanceScale(index, index == kNameInstance ? k : 1.0f);
            void* inst = GetInstance(index);
            // bg is the parent of the texts and icons: it stays, transparent, at the instance's origin.
            void* bg = GetChild(inst, kBgObject);
            SetObjectPos(bg, 0.0f, 0.0f);
            SetVertexColor(bg, 0x00000000);
            SetObjectVisible(GetChild(inst, kBgShadowObject), false);
            SetObjectVisible(GetChild(inst, kPageObject), false);
        }
        void* names = GetInstance(kNameInstance);
        void* icons = GetInstance(kIconInstance);
        void* frame = GetInstance(kFrameInstance);

        // Names (scaled) and the band's rules.
        const float lineHeight = LineHeight(), columnX = ColumnX();
        for (int i = 0; i < 8; i++)
        {
            void* name = GetChild(names, kNameObjects[i]);
            SetObjectVisible(GetChild(names, kCountObjects[i]), false);
            if (i >= kVisibleLines)
            {
                SetObjectVisible(name, false);
                continue;
            }
            SetObjectVisible(name, true);
            SetObjectPos(name, (columnX + t.name[0]) / k, LineY(i) / k);
            SetMessageSize(name, (SheetX() + SheetW() - columnX - t.name[1]) / k, lineHeight / k);
            SetObjectPriority(name, kPriorityText);
        }
        const float ruleX = SheetX() + t.rule[0], ruleW = SheetW() - t.rule[0] - t.rule[1], ruleH = t.rule[2];
        const float ruleTop[4] = {ruleX, LineY(kCursorLine) - ruleH / 2.0f, ruleW, ruleH};
        const float ruleBottom[4] = {ruleX, LineY(kCursorLine + 1) - ruleH / 2.0f, ruleW, ruleH};
        for (int i = 0; i < 8; i++)
        {
            void* icon = GetChild(names, kIconObjects[i]);
            if (i != kRuleTopIcon && i != kRuleBottomIcon)
            {
                SetObjectVisible(icon, false);
                continue;
            }
            Sprite(icon, kRuleRect, i == kRuleTopIcon ? ruleTop : ruleBottom, kPriorityTop, k);
            SetVertexColor(icon, t.colorRule);
            SetObjectVisible(icon, s_band);
        }

        // The lines' icons and counts (their size and place depend on the item), the title, the arrows.
        for (int i = 0; i < 8; i++)
        {
            SetObjectVisible(GetChild(icons, kNameObjects[i]), false);
            void* icon = GetChild(icons, kIconObjects[i]);
            void* count = GetChild(icons, kCountObjects[i]);
            if (i >= kVisibleLines)
            {
                SetObjectVisible(count, false);
                continue;
            }
            const float* size = s_twoSlot[i] ? t.icon2 : t.icon;
            SetObjectVisible(icon, true);
            SetObjectPriority(icon, kPriorityText);
            const float iconX = SheetX() + (columnX - SheetX() - size[0]) / 2.0f;
            SetObjectPos(icon, iconX, LineY(i) + (lineHeight - size[1]) / 2.0f);
            SetTextureSize(icon, size[0], size[1]);
            SetIconRect(icon, !s_hasIcon[i] ? kNoIconRect : s_twoSlot[i] ? t.icon2Rect : t.iconRect);
            // A count is the icon's child: its place is from the icon's top left.
            SetObjectVisible(count, true);
            SetObjectPos(count, SheetX() + t.count[0] - iconX, size[1] - t.count[1]);
            SetMessageSize(count, t.count[2], t.count[3]);
            SetObjectPriority(count, kPriorityTop);
        }
        const float title[4] = {SheetX() + (SheetW() - t.title[1]) / 2.0f, t.title[0], t.title[1], t.title[2]};
        Sprite(GetChild(icons, kIconObjects[kTitleIcon]), kTitleRect, title, kPriorityTitle);
        const float up[4] = {SheetX() + SheetW() - t.arrowUp[0], SheetY() + t.arrowUp[1], t.arrowUp[2], t.arrowUp[3]};
        const float down[4] = {SheetX() + SheetW() - t.arrowDown[0], SheetY() + SheetH() - t.arrowDown[1], t.arrowDown[2], t.arrowDown[3]};
        void* arrowUp = GetChild(icons, kIconObjects[kArrowUpIcon]);
        void* arrowDown = GetChild(icons, kIconObjects[kArrowDownIcon]);
        Sprite(arrowUp, kArrowUpRect, up, kPriorityTop);
        Sprite(arrowDown, kArrowDownRect, down, kPriorityTop);
        SetObjectVisible(arrowUp, s_more[0]);
        SetObjectVisible(arrowDown, s_more[1]);
        for (int i : {kTitleIcon, kArrowUpIcon, kArrowDownIcon})
            SetObjectVisible(GetChild(icons, kCountObjects[i]), false);

        // The frame.
        for (int i = 0; i < 8; i++)
        {
            SetObjectVisible(GetChild(frame, kNameObjects[i]), false);
            SetObjectVisible(GetChild(frame, kCountObjects[i]), false);
            if (i >= kFrameIcons)
                SetObjectVisible(GetChild(frame, kIconObjects[i]), false);
        }
        void* backdrop = GetChild(frame, kIconObjects[kBackdropIcon]);
        Sprite(backdrop, kWhiteRect, t.backdrop, kPriorityBackdrop);
        SetVertexColor(backdrop, 0xFF000000);
        void* strip = GetChild(frame, kIconObjects[kBackdropStripIcon]);
        Sprite(strip, kWhiteRect, t.strip, kPriorityBackdrop);
        SetVertexColor(strip, 0xFF000000);
        void* sheetObj = GetChild(frame, kIconObjects[kSheetIcon]);
        Sprite(sheetObj, kSheetRect, t.sheet, kPrioritySheet);
        SetVertexColor(sheetObj, t.colorSheet);
        Sprite(GetChild(frame, kIconObjects[kRollerIcon]), kRollerRect, t.roller, kPriorityTitle);
        Sprite(GetChild(frame, kIconObjects[kRailIcon]), kRailRect, t.rail, kPriorityTitle);
    }

    void WriteLines()
    {
        void* names = GetInstance(kNameInstance);
        void* icons = GetInstance(kIconInstance);
        int count = static_cast<int>(s_rows.size());
        int first = count, last = -1;
        for (int i = 0; i < kVisibleLines; i++)
        {
            int index = s_lines[i];
            void* name = GetChild(names, kNameObjects[i]);
            void* icon = GetChild(icons, kIconObjects[i]);
            void* countText = GetChild(icons, kCountObjects[i]);
            s_twoSlot[i] = false;
            s_hasIcon[i] = false;
            if (index < 0)
            {
                SetText(name, "");
                SetText(countText, "");
                SetIconRect(icon, kNoIconRect);
                continue;
            }
            first = std::min(first, index);
            last = std::max(last, index);
            const Row& r = s_rows[static_cast<size_t>(index)];
            SetItemName(name, r.id);
            SetColor(name, s_tune.colorName);
            SetTextureIndex(icon, kIconTexture[i]);
            s_hasIcon[i] = SetIcon(i, r.id);
            s_twoSlot[i] = biorand::itembox::IsTwoSlot(r.id);
            SetIconRect(icon, !s_hasIcon[i] ? kNoIconRect : s_twoSlot[i] ? s_tune.icon2Rect : s_tune.iconRect);
            // The count as the bag shows it: in the item's count colour, none where that is 0.
            uint32_t color = reinterpret_cast<uint32_t(__stdcall*)(int)>(kCountColor)(r.id);
            SetText(countText, color != 0 ? biorand::itemboxscreen::CountText(r.id, r.count).c_str() : "");
            if (color != 0)
                SetColor(countText, biorand::itemboxscreen::RgbaToAbgr(color));
        }
        // The arrows: more items above the first line or below the last one.
        s_more[0] = last >= 0 ? first > 0 : count > 0 && s_lines[0] < 0 && s_lines[kVisibleLines - 1] < 0;
        s_more[1] = last >= 0 && last + 1 < count;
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

    // The box window's cursor. The game moves it in state 7 only (and the loader's
    // Hook_ExchangeFreeSlots, during a two-slot exchange), so elsewhere it is where it was last.
    // Read under a guard of its own: the menu outlives the list today, but a fault here shouldn't
    // turn the list off.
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
        LoadTune();
        if (s_tuneChanged)
        {
            s_tuneChanged = false;
            dirty = true;
        }
        Cursor cursor = ReadCursor();
        auto view = biorand::itemboxscreen::ListOf(s_rows, s_viewTop, cursor.slot, cursor.inWindow);
        if (!std::equal(view.lines, view.lines + kVisibleLines, s_lines) || view.band != s_band)
        {
            std::copy(view.lines, view.lines + kVisibleLines, s_lines);
            s_band = view.band;
            dirty = true;
        }
        if (dirty)
            WriteLines();
        Layout();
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
                    SetShown(false); // Show() may have shown the unit while the file was loading
                    return;
                }
                reinterpret_cast<void(__thiscall*)(void*, void*, uint32_t, int)>(kSetGui)(s_unit, gui, kGuiHash, 0);
                // As uGUICommonBG_Black does (0x5A0B43).
                reinterpret_cast<void(__thiscall*)(void*, bool)>(s_vtable[kSlotOpen])(s_unit, true);
                s_bound = true;
                biorand::Log("itembox screen: %s loaded", kGuiPath);
            },
            &code);
        if (!ok)
        {
            s_failed = true;
            biorand::Log("itembox screen: error: exception 0x%08lX binding %s", code, kGuiPath);
            biorand::Guarded([] { SetShown(false); });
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
