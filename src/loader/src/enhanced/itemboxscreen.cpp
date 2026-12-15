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
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <iterator>
#include <mutex>

namespace
{
    using enhanced::itembox::Item;
    using enhanced::itembox::kViewSlots;
    using enhanced::itemboxscreen::Row;

    // --- Game addresses (Jan 28 2025) --------------------------------------------------------------

    // uGUICommonBG_Black::MyDTI::newInstance: uGUICommonBG_Black* (): DTI newInstance
    constexpr uintptr_t kBgBlackNewInstance = 0x5A0AB0;
    constexpr uintptr_t kBgBlackVtable = 0xCD97F0;     // its vtable, 56 slots
    constexpr int kVtableSlots = 56;
    constexpr int kSlotMove = 8;                       // void __thiscall(unit): every frame while shown
    constexpr int kSlotLoaded = 55;                    // void __thiscall(unit): resources ready
    constexpr int kSlotSetSequence = 41;               // bool __thiscall(unit, sequence*, bool)
    constexpr int kSlotOpen = 26;                      // void __thiscall(unit, bool): opens the bound GUI

    // sUnit::mpInstance: the unit manager the inventory registers with
    constexpr uintptr_t kUnit = 0xE2D434;
    constexpr uintptr_t kForceSetup = 0x652AD0;        // sGameUnit: void __thiscall(mgr, unit)
    constexpr uintptr_t kAddBottom = 0x726EC0;         // sUnit: void __thiscall(mgr, line, unit, 0, 0)
    constexpr int kGuiLine = 0x16;                     // the inventory's units' move line

    constexpr uintptr_t kAddResource = 0x5EECF0;       // uGameGUI: void __thiscall(unit, const Request*)
    constexpr uintptr_t kGetResourceGame = 0x5EF550;   // uGameGUI: void* __thiscall(unit, int index)
    constexpr uintptr_t kSetPriority = 0x5F0570;       // uGameGUI: void __thiscall(unit, uint32)
    constexpr uintptr_t kSetResourceGame = 0x5F05E0;   // uGameGUI: void __thiscall(unit, rGUI*, uint32 hash, int)
    constexpr uintptr_t kGetInstAnimationFromIndex = 0x5EF150; // uGameGUI: cGUIInst* __thiscall(unit, int index)
    // uGameGUI: cGUIObj* __thiscall(unit, cGUIInst*, int index)
    constexpr uintptr_t kGetObjMessageGameFromIndex = 0x5EF240;
    constexpr uintptr_t kGetFlow = 0x883880;           // uGUI: sequence* __thiscall(unit, int id)
    // uGameGUI::setMessage: void __thiscall(unit, cGUIObj*, file, index)
    constexpr uintptr_t kGameGuiSetMessage = 0x5F0170;
    // cGUIObjMessage::setMessage: void __thiscall(cGUIObjMessage*, const char*, int)
    constexpr uintptr_t kObjMessageSetMessage = 0x893F80;
    constexpr uintptr_t kSetTextureId = 0x894C00;      // void __thiscall(cGUIObjTexture*, int texture id)
    constexpr uintptr_t kSetTextureRect = 0x894C60;    // void __thiscall(cGUIObjTexture*, const float[4]): "mTextureRect"
    constexpr uintptr_t kSetColor = 0x893810;          // void __thiscall(cGUIObjMessage*, const uint32_t*): "Color", +0xC4
    constexpr uintptr_t kReplaceTexture = 0x885D40;    // rTexture* __thiscall(rGUI*, int id, rTexture*)
    constexpr uintptr_t kInventoryManager = 0xDCEBD0;
    constexpr uintptr_t kGetItemTexture = 0x5D79B0;    // sSubMenu: rTexture* __thiscall(inventory manager, item id)
    // The inventory menu's state (+0x294; the switch at 0x5E1E8E): 7 runs the partner's bag's cursor
    // (0x5E3B74), i.e. the cursor is in the box window.
    constexpr int kMenuStateBoxWindow = 7;
    // sItem: u32 __stdcall(item id): 0xRRGGBBAA, 0 = the bag shows no count
    constexpr uintptr_t kGetPrintColor = 0x4DC9C0;
    constexpr uintptr_t kAddRef = 0x71BE40;            // cResource: __thiscall(resource)
    constexpr uintptr_t kRelease = 0x71C1E0;           // cResource: __thiscall(resource)

    constexpr uintptr_t kGuiDti = 0xE2E8DC;            // rGUI::DTI
    constexpr uintptr_t kSetPositionX = 0x8942E0;      // cGUIObj2D: void __thiscall(cGUIObj*, float): "PosX", +0x80
    constexpr uintptr_t kSetPositionY = 0x894310;      // cGUIObj2D: void __thiscall(cGUIObj*, float): "PosY", +0x84
    // cGUIObject::setPriority: void __thiscall(cGUIObj*, int): "Priority", u16 +0x60
    constexpr uintptr_t kObjectSetPriority = 0x894370;
    constexpr uintptr_t kSetVisible = 0x895190;        // cGUIObject: void __thiscall(cGUIObj*, bool): "Visible"
    constexpr uintptr_t kSetRotationZ = 0x894650;      // void __thiscall(cGUIObj2D*, float): "Rotation"
    constexpr uintptr_t kSetControlPoint = 0x893890;   // void __thiscall(cGUIObj2D*, int): "ControlPoint" (the pivot)
    // void __thiscall(cGUIObjMessage*, int): "Layout", byte +0x100 (alignment)
    constexpr uintptr_t kSetLayout = 0x893EE0;
    constexpr uintptr_t kSetLetterSpace = 0x893F10;    // void __thiscall(cGUIObjMessage*, int): "LetterSpace", s16 +0x106
    // void __thiscall(cGUIObjMessage*, const float[2]): "Size", +0xD0
    constexpr uintptr_t kSetSize = 0x8949B0;
    // cGUIObjTexture virtuals (its properties: 0x88FFC0, 0x88DB30, 0x88EBC0, 0x88FDC0).
    constexpr int kSlotVertexColor = 22;               // void (const uint32_t*): "VertexColor", the four corners +0xB0-0xBC
    constexpr int kSlotTextureSize = 25;               // void (const float[2]): "Size", +0xC0
    // cGUIInstNull::setPositionX: void __thiscall(cGUIInst*, float): "PosX", +0xA0
    constexpr uintptr_t kSetInstanceX = 0x880610;
    // cGUIInstNull::setPositionY: void __thiscall(cGUIInst*, float): "PosY", +0xA4
    constexpr uintptr_t kSetInstanceY = 0x880640;
    // uGameGUI: void __thiscall(unit, cGUIInst*, bool) (instances only)
    constexpr uintptr_t kSetInstActiveEx = 0x5F0030;
    // cGUIInstNull::setColorScale: void __thiscall(cGUIInst*, const float[4]): "ColorScale", +0x90
    constexpr uintptr_t kSetInstanceColor = 0x880240;
    // cGUIInstNull::setScaleX: void __thiscall(cGUIInst*, float): "SclX"
    constexpr uintptr_t kSetInstanceSclX = 0x880A20;
    // cGUIInstNull::setScaleY: void __thiscall(cGUIInst*, float): "SclY"
    constexpr uintptr_t kSetInstanceSclY = 0x880A50;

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
    using enhanced::itemboxscreen::kCursorLine;
    using enhanced::itemboxscreen::kVisibleLines;
    // The unit's instances (kGetInstAnimationFromIndex takes the index in the file's instance table): i_black,
    // i_panel01, i_cursor_l, i_panel02, i_panel03, i_cursor_r, i_panel04, Null. Each i_panel is an
    // instance of the a_panel animation, whose objects (kGetObjMessageGameFromIndex takes the index in the animation)
    // are a_panel, bg, txt_page, txt_item_name01-08, then icon_itemNN and txt_item_numNN in turn.
    // An instance draws over the ones after it in the table; within one, Priority orders the objects.
    // Three instances, top to bottom: the names and the band (scaled, Tune::scale), the icons, counts,
    // title and arrows, and the frame (the backdrop, the sheet, the roller and the rail).
    // (i_panel03 draws over i_panel02, which draws under i_panel01.)
    constexpr int kNameInstance = 1;  // i_panel01
    constexpr int kIconInstance = 4;  // i_panel03
    constexpr int kFrameInstance = 3; // i_panel02
    // RE0's inventory menu is a GUI unit itself (ui\\20_sub\\sub; 0x5E14AB and its neighbours show and
    // hide its instances with ecx = the menu). Its tabs (Partner, Map, Files, Options, Exit) are its
    // instances 62-66 (i_main_partner ... i_main_exit): hidden while the box screen is up.
    constexpr size_t kMenuStateOffset = 0x294;
    constexpr int kDecoInstance = 6;  // i_panel04: decorations (Tune::deco, layer 2) and the preview
    constexpr int kPreviewIcon = 7;   // i_panel04's last icon
    constexpr int kShownInstances[] = {kNameInstance, kIconInstance, kFrameInstance, kDecoInstance};
    constexpr int kHiddenInstances[] = {2, 5}; // i_cursor_l, i_cursor_r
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
    // Texture 1 (map_00_ID_HQ in the file) is the generator's 2048x2048 sheet texture: RE1HD's sub
    // screen atlas (sub_status_00_ID_HQ, opaque) with sub_item_00_ID_HQ at (1920, 1920): ItemBoxSheet.Build.
    // Every sprite's rect in it (mTextureRect: left, top, right, bottom, in pixels) is in Tune.
    constexpr int kSheetTexture = 1;
    constexpr int kSequenceStart = 1;

    // The layout, in the GUI's 1280x720 units (origin top left; 1.25 pixels a unit in a 1600x900
    // window), as RE1HD's. RE1HD draws the sheet 535x397 (its ITEMBOX_TOP, CENTER and BOTTOM areas are
    // x 186-721, y 64-460, the band 229-295): rows 66 units high. The sheet goes over the inventory's
    // left side (the status window, the box window, the partner's panel and the command list), between
    // the tabs and the message bar, on a black backdrop as RE1HD's frame, with RE1HD's title above it.
    // A debug run can change any of it while the game runs (enhanced-itembox-layout.ini, LoadTune).
    // A decoration: a sprite of any part of the sheet texture, for the frame. layer 0 draws under the
    // list (i_panel02, after the frame's own sprites), 1 over everything (i_panel01), 2 in i_panel04.
    struct Deco
    {
        float v[10] = {};   // layer, src left, top, right, bottom, x, y, w, h, priority
        uint32_t color = 0xFFFFFFFF;
    };
    constexpr int kMaxDecos = 16;

    struct Tune
    {
        // Where each piece comes from in the sheet texture.
        float sheetSrc[4] = {144.0f, 1344.0f, 862.0f, 1853.0f};   // RE1HD's item box sheet
        float titleSrc[4] = {1637.0f, 1299.0f, 1789.0f, 1322.0f}; // "Item box"
        float rollerSrc[4] = {28.0f, 928.0f, 800.0f, 1008.0f};
        float railSrc[4] = {50.0f, 1452.0f, 124.0f, 1978.0f};
        float ruleSrc[4] = {1920.0f, 2021.0f, 2048.0f, 2027.0f};  // sub_item's
        float arrowUpSrc[4] = {2016.0f, 1924.0f, 2048.0f, 1950.0f};
        float arrowDownSrc[4] = {2016.0f, 1954.0f, 2048.0f, 1982.0f};
        float fillSrc[4] = {8.0f, 1032.0f, 24.0f, 1048.0f};       // opaque texels, tinted colorFill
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
        // The icons' instance's scale (it draws the counts bigger); its places and sizes are divided by it.
        float iconScale[1] = {1.0f};
        float name[2] = {8.0f, 24.0f};                       // from the icon column's line, from the sheet's right
        // RE0's item icons are 100x80 (200x80 for a two-slot item).
        float icon[2] = {71.0f, 57.0f};
        float icon2[2] = {100.0f, 40.0f};
        // The icons' column: left and right insets from the sheet's left edge and the column's line.
        float iconColumn[2] = {0.0f, 0.0f};
        // A two-slot icon in the list: rotation (degrees, about its top left), x and y offsets from its
        // centred place, and its count's rotation (a count is the icon's child).
        float icon2Turn[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        // The icons' mTextureRect (left, top, right, bottom) in the swapped-in item icon. A 100x80 icon
        // maps with its own size, a 200x80 one with the file's texture entry (128x128): (0, 0, 128, 51.2)
        // is all of it (200x80 cut the stock and the magazine off, and repeated the barrel).
        float iconRect[4] = {0.0f, 0.0f, 100.0f, 80.0f};
        float icon2Rect[4] = {0.0f, 0.0f, 128.0f, 51.2f};
        // From the sheet's left and the icon's bottom, w, h. The text is centred in it: a narrow box
        // keeps short counts at the icon's bottom left and long ones ("100%") on the sheet.
        float count[4] = {0.0f, 22.0f, 56.0f, 22.0f};
        float count2[2] = {0.0f, 22.0f};
        // The item on the cursor line, larger (as RE1HD shows the chosen item): x, y, w, h of the box it
        // is fitted into (a two-slot icon keeps its 5:2 shape), and its priority. w 0 turns it off.
        float preview[5] = {0.0f, 0.0f, 0.0f, 0.0f, 6.0f};
        // A two-slot item's preview: x, y, w, h (its icon's own size, not fitted), rotation, control point.
        // w 0 fits it into preview's box like the others.
        float preview2[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        // The inventory menu's instances to hide while the box screen is up (-1: none), and how: 0 the
        // instance's visibility, 1 its ColorScale (alpha 0, back to 1 after; the game keeps showing and
        // hiding them as it does). 2 and 3 are the condition display (iS_condition_L and _R).
        float menuHide[9] = {2.0f, 3.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, 1.0f};
        // And objects of one of its instances: the instance, then up to 7 objects (-1: none). The tab
        // buttons are objects 2-6 of i_main_window (main_partner_off ... main_exit_off).
        float menuChild[8] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, -1.0f, -1.0f};                     // a two-slot item's: from the sheet's left and the icon's bottom
        // Message Layout (alignment) and LetterSpace for the names and counts; -999 keeps the file's.
        float nameText[2] = {-999.0f, -999.0f};
        float countText[2] = {-999.0f, -999.0f};
        // Colours (0xAABBGGRR): the names as RE1HD's, its red cursor rules (176, 99, 77 on its screen),
        // and the sheet as RE1HD draws it, browner than the texture: (0.95, 0.81, 0.78).
        uint32_t colorName = 0xFFD8E8E8;
        uint32_t colorRule = 0xFF4D63B0;
        uint32_t colorSheet = 0xFFC8D0F2;
        uint32_t colorFill = 0xFF000000;
        uint32_t colorTitle = 0xFFFFFFFF;
        uint32_t colorRoller = 0xFFFFFFFF;
        uint32_t colorRail = 0xFFFFFFFF;
        // An arrow with nothing more that way: 0 hides it, otherwise it is drawn in this colour.
        uint32_t colorArrowOff = 0;
        Deco deco[kMaxDecos];
    };
    Tune s_tune;
    bool s_tuneDefaulted;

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
        return reinterpret_cast<void*(__thiscall*)(void*, int)>(kGetInstAnimationFromIndex)(s_unit, index);
    }

    void* GetChild(void* instance, int index)
    {
        if (instance == nullptr)
            return nullptr;
        return reinterpret_cast<void*(__thiscall*)(void*, void*, int)>(kGetObjMessageGameFromIndex)(
            s_unit, instance, index);
    }

    void SetText(void* obj, const char* text)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, const char*, int)>(kObjMessageSetMessage)(obj, text,
                                                                                         static_cast<int>(std::strlen(text)));
    }

    void SetItemName(void* obj, int id)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, void*, int, int)>(kGameGuiSetMessage)(
                s_unit, obj, kMessageItemName, id);
    }

    // Puts the item's icon into the row's texture. Returns false if there is none (the row's texture
    // still has the last one).
    bool SetIcon(int row, int id)
    {
        void* gui = At<void*>(s_unit, kUnitGui);
        void* inventory = *reinterpret_cast<void**>(kInventoryManager);
        if (gui == nullptr || inventory == nullptr)
            return false;
        void* tex = reinterpret_cast<void*(__thiscall*)(void*, int)>(kGetItemTexture)(inventory, id);
        if (tex == nullptr)
            return false;
        reinterpret_cast<void(__thiscall*)(void*)>(kAddRef)(tex);
        void* old = reinterpret_cast<void*(__thiscall*)(void*, int, void*)>(kReplaceTexture)(
            gui, kIconTexture[row], tex);
        if (old != nullptr)
            reinterpret_cast<void(__thiscall*)(void*)>(kRelease)(old);
        return true;
    }

    void SetObjectPos(void* obj, float x, float y)
    {
        if (obj == nullptr)
            return;
        reinterpret_cast<void(__thiscall*)(void*, float)>(kSetPositionX)(obj, x);
        reinterpret_cast<void(__thiscall*)(void*, float)>(kSetPositionY)(obj, y);
    }

    void SetObjectVisible(void* obj, bool visible)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, bool)>(kSetVisible)(obj, visible);
    }

    void SetObjectPriority(void* obj, int priority)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, int)>(kObjectSetPriority)(obj, priority);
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
            reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetSize)(obj, size);
    }

    // Alignment and letter spacing (-999: leave as the file has them). They apply when the text is set.
    void SetTextStyle(void* obj, const float* style)
    {
        if (obj == nullptr)
            return;
        if (style[0] > -999.0f)
            reinterpret_cast<void(__thiscall*)(void*, int)>(kSetLayout)(obj, static_cast<int>(style[0]));
        if (style[1] > -999.0f)
            reinterpret_cast<void(__thiscall*)(void*, int)>(kSetLetterSpace)(obj, static_cast<int>(style[1]));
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
            reinterpret_cast<void(__thiscall*)(void*, int)>(kSetTextureId)(obj, id);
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
            reinterpret_cast<void(__thiscall*)(void*, void*, bool)>(kSetInstActiveEx)(s_unit, inst, visible);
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
    float SheetSrcW() { return s_tune.sheetSrc[2] - s_tune.sheetSrc[0]; }
    float SheetSrcH() { return s_tune.sheetSrc[3] - s_tune.sheetSrc[1]; }
    float LineHeight() { return kSheetLineStep * SheetH() / SheetSrcH(); }
    float ColumnX() { return SheetX() + kSheetColumn * SheetW() / SheetSrcW(); }
    float LineY(int line) { return SheetY() + kSheetFirstLine * SheetH() / SheetSrcH() + LineHeight() * static_cast<float>(line); }

    // The screen's look (biorand/re0#172), in the layout file's form (see LoadTune), applied over Tune's
    // values at the start and before a layout file. Rects are in the sheet texture (ItemBoxSheet: RE1HD's
    // atlas with sub_item at 1920,1920, RE0's frame strip at 1400,1512 and its portrait bezel at
    // 1540,1350); places are in the GUI's 1280x720 units (RE0's inventory background's pixels):
    //  * RE0's frame stone (ItemBoxSheet's stone patch, shaded) over its status screen, between the
    //    rail and the portrait (deco4, 7, 8); its condition (iS_condition_L and _R) is faded out too;
    //  * the paper close against RE0's frame, rows 84 pixels as RE1HD's, a gradient shadow at its top
    //    and above the roller (deco15, deco10);
    //  * names at 1.15 with letter spacing 1, counts left-aligned and a little bigger (icon_scale);
    //  * icons in the ruled span with their art's margins cropped; long items diagonal;
    //  * the rail with RE1HD's arrow tiles (dimmed at the ends), the roller with copper caps and a brass
    //    clip (deco12-14), a metal line under it (deco6), the rail's edge beside the bag (deco3);
    //  * RE0's frame stone over the outer tab plates (the tabs are hidden: menu_child), and the title on
    //    the middle plate, drawn three times as it is faint (deco2, deco9; deco11, deco16, deco5).
    constexpr const char* kDefaultLayout =
        "scale=1.15\n"
        "name_text=-999,1\n"
        "icon=64,52\n"
        "icon_rect=6,4,94,76\n"
        "icon2=81,32\n"
        "icon_column=22,6\n"
        "icon2_turn=28,12.4,-17,-28\n"
        "rule=16,20,5\n"
        "title=0,0,0\n"
        "roller_src=30,928,800,1008\n"
        "roller=218,501,546,52\n"
        "rail=762,90,40,463\n"
        "arrow_up_src=871,313,919,349\n"
        "arrow_down_src=871,363,919,399\n"
        "arrow_up=-7,2,30,23\n"
        "arrow_down=-7,38,30,23\n"
        "count_text=0,-999\n"
        "count=31,24,56,22\n"
        "count2=0,0\n"
        "fill_src=1472,782,1484,794\n"
        "color_fill=0xFFFFFFFF\n"
        "deco3=2,52,1460,72,1930,803,196,10,362\n"
        "color_rule=0xFF4D63B0\n"
        "deco13=1,30,928,62,1008,218,501,23,52,7\n"
        "deco13_color=0xFF90A8D8\n"
        "deco14=1,768,928,800,1008,741,501,23,52,7\n"
        "deco14_color=0xFF90A8D8\n"
        "color_arrow_off=0xFF606060\n"
        "deco12=1,52,1460,72,1930,208,90,10,463,9\n"
        "deco12_color=0xFF60A0C8\n"
        "deco6=2,1472,782,1484,794,803,90,6,106,3\n"
        "color_roller=0xFFD0C8C0\n"
        "deco10=0,866,1870,878,1430,218,480,544,26,3\n"
        "deco10_color=0xB0000000\n"
        "deco15=0,866,1430,878,1870,218,92,544,14,3\n"
        "deco15_color=0xC0000000\n"
        "sheet=218,92,544,416\n"
        "icon_scale=1.15\n"
        "backdrop=212,88,590,474\n"
        "strip=802,196,14,366\n"
        "deco4=2,1400,1560,1500,1660,803,90,113,106,2\n"
        "deco4_color=0xFFB8C4CE\n"
        "deco7=2,866,1430,878,1870,803,90,113,16,3\n"
        "deco7_color=0x90000000\n"
        "deco8=2,866,1870,878,1430,803,180,113,16,3\n"
        "deco8_color=0x90000000\n"
        "deco2=2,1400,1512,1535,1544,214,46,188,40,1\n"
        "deco9=2,1647,1512,2000,1544,563,46,490,40,1\n"
        "deco11=1,1637,1299,1789,1322,418.7,58.3,121.6,18.4,8\n"
        "deco16=1,866,1430,878,1870,218,92,4,409,8\n"
        "deco5=1,866,1430,878,1870,222,92,4,409,8\n"
        "color_rail=0xFFC8C8C8\n"
        "deco16_color=0x90000000\n"
        "deco5_color=0x50000000\n"
        "deco1=0,866,1430,878,1870,226,92,4,409,3\n"
        "deco1_color=0x28000000\n"
        "deco6_color=0x80000000\n";

    // --- Live layout (debug) --------------------------------------------------------------------------
    // With enhanced-debug.ini, <game>\enhanced-itembox-layout.ini sets Tune's values while the game runs:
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
            {"arrow_down", s_tune.arrowDown, 4}, {"scale", s_tune.scale, 1}, {"icon_scale", s_tune.iconScale, 1}, {"name", s_tune.name, 2},
            {"icon", s_tune.icon, 2}, {"icon2", s_tune.icon2, 2}, {"count", s_tune.count, 4},
            {"icon_rect", s_tune.iconRect, 4}, {"icon2_rect", s_tune.icon2Rect, 4},
            {"count2", s_tune.count2, 2}, {"preview", s_tune.preview, 5}, {"preview2", s_tune.preview2, 6}, {"menu_hide", s_tune.menuHide, 9}, {"menu_child", s_tune.menuChild, 8},
            {"icon_column", s_tune.iconColumn, 2}, {"icon2_turn", s_tune.icon2Turn, 4}, {"name_text", s_tune.nameText, 2}, {"count_text", s_tune.countText, 2},
            {"sheet_src", s_tune.sheetSrc, 4}, {"title_src", s_tune.titleSrc, 4}, {"roller_src", s_tune.rollerSrc, 4},
            {"rail_src", s_tune.railSrc, 4}, {"rule_src", s_tune.ruleSrc, 4}, {"arrow_up_src", s_tune.arrowUpSrc, 4},
            {"arrow_down_src", s_tune.arrowDownSrc, 4}, {"fill_src", s_tune.fillSrc, 4},
        };
        const TuneColor colors[] = {
            {"color_name", &s_tune.colorName}, {"color_rule", &s_tune.colorRule}, {"color_sheet", &s_tune.colorSheet},
            {"color_fill", &s_tune.colorFill}, {"color_title", &s_tune.colorTitle},
            {"color_roller", &s_tune.colorRoller}, {"color_rail", &s_tune.colorRail},
            {"color_arrow_off", &s_tune.colorArrowOff},
        };
        char* eq = std::strchr(line, '=');
        if (eq == nullptr)
            return;
        *eq = '\0';
        const char* key = line;
        const char* value = eq + 1;
        // decoN=layer,l,t,r,b,x,y,w,h[,priority] and decoN_color=0xAABBGGRR, N 1-16.
        char* numberEnd = nullptr;
        long n = std::strncmp(key, "deco", 4) == 0 ? std::strtol(key + 4, &numberEnd, 10) : 0;
        if (n >= 1 && n <= kMaxDecos && numberEnd != key + 4)
        {
            const size_t used = static_cast<size_t>(numberEnd - key);
            Deco& d = s_tune.deco[n - 1];
            if (std::strcmp(key + used, "_color") == 0)
            {
                d.color = static_cast<uint32_t>(std::strtoul(value, nullptr, 0));
                return;
            }
            if (key[used] == '\0')
            {
                d.v[9] = static_cast<float>(kPriorityTitle);
                for (int i = 0; i < 10 && *value != '\0'; i++)
                {
                    char* end = nullptr;
                    float v = std::strtof(value, &end);
                    if (end == value)
                        break;
                    d.v[i] = v;
                    value = *end == ',' ? end + 1 : end;
                }
                return;
            }
        }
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
        enhanced::Log("itembox screen: layout: unknown key '%s'", key);
    }

    // Every 10 frames: when the file's time changed, start from the defaults and apply it.
    void ApplyTuneLine(char* line);

    // Tune's values with kDefaultLayout applied.
    Tune DefaultTune()
    {
        Tune saved = s_tune;
        s_tune = Tune{};
        static char text[4096];
        const size_t length = std::min(std::strlen(kDefaultLayout), sizeof(text) - 1);
        std::memcpy(text, kDefaultLayout, length);
        text[length] = '\0';
        char* next = nullptr;
        for (char* line = strtok_s(text, "\n", &next); line != nullptr; line = strtok_s(nullptr, "\n", &next))
            ApplyTuneLine(line);
        Tune result = s_tune;
        s_tune = saved;
        return result;
    }

    void LoadTune()
    {
        if (!enhanced::DebugEnabled() || ++s_tuneFrames < 10)
            return;
        s_tuneFrames = 0;
        wchar_t path[MAX_PATH * 2];
        if (!enhanced::FormatPath(path, L"%s\\enhanced-itembox-layout.ini", enhanced::GameDir()))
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
        s_tune = DefaultTune();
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
        enhanced::Log("itembox screen: layout from enhanced-itembox-layout.ini (%d lines)", lines);
    }

    // Everything but the lines' contents, every frame: the sequences animate the objects.
    void Layout()
    {
        const Tune& t = s_tune;
        for (int index : kHiddenInstances)
            SetInstanceVisible(index, false);
        const float k = t.scale[0] > 0.1f ? t.scale[0] : 1.0f;
        const float q = t.iconScale[0] > 0.1f ? t.iconScale[0] : 1.0f;
        for (int index : kShownInstances)
        {
            SetInstanceVisible(index, true);
            SetInstancePos(index, 0.0f, 0.0f);
            SetInstanceColor(index);
            SetInstanceScale(index, index == kNameInstance ? k : index == kIconInstance ? q : 1.0f);
            if (index == kDecoInstance)
            {
                for (int i = 0; i < 8; i++)
                {
                    SetObjectVisible(GetChild(GetInstance(index), kNameObjects[i]), false);
                    SetObjectVisible(GetChild(GetInstance(index), kCountObjects[i]), false);
                }
            }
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
            Sprite(icon, t.ruleSrc, i == kRuleTopIcon ? ruleTop : ruleBottom, kPriorityTop, k);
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
            const float colLeft = SheetX() + t.iconColumn[0], colRight = columnX - t.iconColumn[1];
            const bool turn = s_twoSlot[i] && t.icon2Turn[0] != 0.0f;
            const float iconX = colLeft + (colRight - colLeft - size[0]) / 2.0f + (turn ? t.icon2Turn[1] : 0.0f);
            SetObjectPos(icon, iconX / q, (LineY(i) + (lineHeight - size[1]) / 2.0f + (turn ? t.icon2Turn[2] : 0.0f)) / q);
            SetTextureSize(icon, size[0] / q, size[1] / q);
            reinterpret_cast<void(__thiscall*)(void*, int)>(kSetControlPoint)(icon, 0);
            reinterpret_cast<void(__thiscall*)(void*, float)>(kSetRotationZ)(icon, turn ? t.icon2Turn[0] : 0.0f);
            reinterpret_cast<void(__thiscall*)(void*, float)>(kSetRotationZ)(count, turn ? t.icon2Turn[3] : 0.0f);
            SetIconRect(icon, !s_hasIcon[i] ? kNoIconRect : s_twoSlot[i] ? t.icon2Rect : t.iconRect);
            // A count is the icon's child: its place is from the icon's top left.
            SetObjectVisible(count, true);
            if (turn)
            {
                // Where a one-slot item's count goes, in the turned icon's frame (rotated about its
                // top left, clockwise on the screen), plus count2's offset.
                const float iconY = LineY(i) + (lineHeight - size[1]) / 2.0f + t.icon2Turn[2];
                const float dx = SheetX() + t.count[0] + t.count2[0] - iconX;
                const float dy = LineY(i) + (lineHeight + t.icon[1]) / 2.0f - t.count[1] + t.count2[1] - iconY;
                const float a = t.icon2Turn[0] * 3.14159265f / 180.0f;
                const float c = std::cos(a), sn = std::sin(a);
                SetObjectPos(count, (c * dx + sn * dy) / q, (-sn * dx + c * dy) / q);
            }
            else
            {
                const float* countAt = s_twoSlot[i] ? t.count2 : t.count;
                SetObjectPos(count, (SheetX() + countAt[0] - iconX) / q, (size[1] - countAt[1]) / q);
            }
            SetMessageSize(count, t.count[2] / q, t.count[3] / q);
            SetObjectPriority(count, kPriorityTop);
        }
        const float title[4] = {SheetX() + (SheetW() - t.title[1]) / 2.0f, t.title[0], t.title[1], t.title[2]};
        void* titleObj = GetChild(icons, kIconObjects[kTitleIcon]);
        Sprite(titleObj, t.titleSrc, title, kPriorityTitle, q);
        SetVertexColor(titleObj, t.colorTitle);
        const float up[4] = {SheetX() + SheetW() - t.arrowUp[0], SheetY() + t.arrowUp[1], t.arrowUp[2], t.arrowUp[3]};
        const float down[4] = {SheetX() + SheetW() - t.arrowDown[0], SheetY() + SheetH() - t.arrowDown[1], t.arrowDown[2], t.arrowDown[3]};
        void* arrowUp = GetChild(icons, kIconObjects[kArrowUpIcon]);
        void* arrowDown = GetChild(icons, kIconObjects[kArrowDownIcon]);
        Sprite(arrowUp, t.arrowUpSrc, up, kPriorityTop, q);
        Sprite(arrowDown, t.arrowDownSrc, down, kPriorityTop, q);
        SetObjectVisible(arrowUp, s_more[0] || t.colorArrowOff != 0);
        SetObjectVisible(arrowDown, s_more[1] || t.colorArrowOff != 0);
        SetVertexColor(arrowUp, s_more[0] ? 0xFFFFFFFF : t.colorArrowOff);
        SetVertexColor(arrowDown, s_more[1] ? 0xFFFFFFFF : t.colorArrowOff);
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
        Sprite(backdrop, t.fillSrc, t.backdrop, kPriorityBackdrop);
        SetVertexColor(backdrop, t.colorFill);
        void* strip = GetChild(frame, kIconObjects[kBackdropStripIcon]);
        Sprite(strip, t.fillSrc, t.strip, kPriorityBackdrop);
        SetVertexColor(strip, t.colorFill);
        void* sheetObj = GetChild(frame, kIconObjects[kSheetIcon]);
        Sprite(sheetObj, t.sheetSrc, t.sheet, kPrioritySheet);
        SetVertexColor(sheetObj, t.colorSheet);
        void* roller = GetChild(frame, kIconObjects[kRollerIcon]);
        Sprite(roller, t.rollerSrc, t.roller, kPriorityTitle);
        SetVertexColor(roller, t.colorRoller);
        void* rail = GetChild(frame, kIconObjects[kRailIcon]);
        Sprite(rail, t.railSrc, t.rail, kPriorityTitle);
        SetVertexColor(rail, t.colorRail);

        // Decorations, each on the next free icon of its layer: i_panel02's icons 6-8, i_panel01's 3-8
        // (scaled), i_panel04's 1-8.
        void* deco = GetInstance(kDecoInstance);
        struct Layer { void* inst; int next; int end; float scale; };
        Layer layers[3] = {{frame, kFrameIcons, 8, 1.0f}, {names, 2, 8, k}, {deco, 0, kPreviewIcon, 1.0f}};
        for (const Deco& d : t.deco)
        {
            if (d.v[7] <= 0.0f || d.v[8] <= 0.0f)
                continue;
            int layer = static_cast<int>(d.v[0]);
            if (layer < 0 || layer > 2 || layers[layer].next >= layers[layer].end)
                continue;
            Layer& l = layers[layer];
            void* obj = GetChild(l.inst, kIconObjects[l.next++]);
            Sprite(obj, d.v + 1, d.v + 5, static_cast<int>(d.v[9]), l.scale);
            SetVertexColor(obj, d.color);
        }
        for (Layer& l : layers)
        {
            for (; l.next < l.end; l.next++)
                SetObjectVisible(GetChild(l.inst, kIconObjects[l.next]), false);
        }

        // The preview: the cursor line's icon texture, fitted into its box.
        void* preview = GetChild(deco, kIconObjects[kPreviewIcon]);
        const bool showPreview = t.preview[2] > 0.0f && s_band && s_hasIcon[kCursorLine];
        SetObjectVisible(preview, showPreview);
        if (showPreview)
        {
            const bool two = s_twoSlot[kCursorLine];
            const float aspect = two ? 2.5f : 1.25f;
            float w = t.preview[2], h = w / aspect;
            if (h > t.preview[3])
            {
                h = t.preview[3];
                w = h * aspect;
            }
            SetTextureIndex(preview, kIconTexture[kCursorLine]);
            SetIconRect(preview, two ? t.icon2Rect : t.iconRect);
            const bool own = two && t.preview2[2] > 0.0f;
            reinterpret_cast<void(__thiscall*)(void*, int)>(kSetControlPoint)(preview, own ? static_cast<int>(t.preview2[5]) : 0);
            reinterpret_cast<void(__thiscall*)(void*, float)>(kSetRotationZ)(preview, own ? t.preview2[4] : 0.0f);
            if (own)
            {
                SetObjectPos(preview, t.preview2[0], t.preview2[1]);
                SetTextureSize(preview, t.preview2[2], t.preview2[3]);
            }
            else
            {
                SetObjectPos(preview, t.preview[0] + (t.preview[2] - w) / 2.0f, t.preview[1] + (t.preview[3] - h) / 2.0f);
                SetTextureSize(preview, w, h);
            }
            SetObjectPriority(preview, static_cast<int>(t.preview[4]));
            SetVertexColor(preview, 0xFFFFFFFF);
        }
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
            SetTextStyle(name, s_tune.nameText);
            SetTextStyle(countText, s_tune.countText);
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
            s_twoSlot[i] = enhanced::itembox::IsTwoSlot(r.id);
            SetIconRect(icon, !s_hasIcon[i] ? kNoIconRect : s_twoSlot[i] ? s_tune.icon2Rect : s_tune.iconRect);
            // The count as the bag shows it: in the item's count colour, none where that is 0.
            uint32_t color = reinterpret_cast<uint32_t(__stdcall*)(int)>(kGetPrintColor)(r.id);
            SetText(countText, color != 0 ? enhanced::itemboxscreen::CountText(r.id, r.count).c_str() : "");
            if (color != 0)
                SetColor(countText, enhanced::itemboxscreen::RgbaToAbgr(color));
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
        s_rows = enhanced::itemboxscreen::RowsOf(s_slots, s_viewTop, s_view);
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
        if (cursor != nullptr && !enhanced::Guarded([&] {
                c.slot = *cursor;
                c.inWindow = state == nullptr || *state == kMenuStateBoxWindow;
            }))
            c = {};
        if (c.slot < 0 || c.slot >= kViewSlots)
            c = {};
        return c;
    }

    // The inventory menu's tabs, from its state's address (Show's menuState).
    void SetMenuTabsVisible(const volatile int* menuState, bool visible)
    {
        if (menuState == nullptr)
            return;
        void* menu = const_cast<char*>(reinterpret_cast<const volatile char*>(menuState)) - kMenuStateOffset;
        const bool byColor = s_tune.menuHide[8] > 0.5f;
        for (int k = 0; k < 8; k++)
        {
            int index = static_cast<int>(s_tune.menuHide[k]);
            if (index < 0)
                continue;
            void* inst = reinterpret_cast<void*(__thiscall*)(void*, int)>(kGetInstAnimationFromIndex)(menu, index);
            if (inst == nullptr)
                continue;
            if (byColor)
            {
                const float color[4] = {1.0f, 1.0f, 1.0f, visible ? 1.0f : 0.0f};
                reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetInstanceColor)(inst, color);
            }
            else
            {
                reinterpret_cast<void(__thiscall*)(void*, void*, bool)>(kSetInstActiveEx)(menu, inst, visible);
            }
        }
        if (s_tune.menuChild[0] >= 0.0f)
        {
            void* inst = reinterpret_cast<void*(__thiscall*)(void*, int)>(kGetInstAnimationFromIndex)(
                menu, static_cast<int>(s_tune.menuChild[0]));
            for (int k = 1; inst != nullptr && k < 8; k++)
            {
                if (s_tune.menuChild[k] >= 0.0f)
                {
                    void* obj = reinterpret_cast<void*(__thiscall*)(void*, void*, int)>(kGetObjMessageGameFromIndex)(
                        menu, inst, static_cast<int>(s_tune.menuChild[k]));
                    SetObjectVisible(obj, visible);
                }
            }
        }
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
            void* seq = reinterpret_cast<void*(__thiscall*)(void*, int)>(kGetFlow)(s_unit, kSequenceStart);
            auto set = reinterpret_cast<bool(__thiscall*)(void*, void*, bool)>(s_vtable[kSlotSetSequence]);
            if (seq != nullptr)
                set(s_unit, seq, true);
            s_started = true;
            dirty = true;
        }
        if (!s_tuneDefaulted)
        {
            s_tune = DefaultTune();
            s_tuneDefaulted = true;
            s_tuneChanged = true;
        }
        LoadTune();
        if (s_tuneChanged)
        {
            s_tuneChanged = false;
            dirty = true;
        }
        Cursor cursor = ReadCursor();
        auto view = enhanced::itemboxscreen::ListOf(s_rows, s_viewTop, cursor.slot, cursor.inWindow);
        if (!std::equal(view.lines, view.lines + kVisibleLines, s_lines) || view.band != s_band)
        {
            std::copy(view.lines, view.lines + kVisibleLines, s_lines);
            s_band = view.band;
            dirty = true;
        }
        // The objects' sizes first: a message lays its text out in its size when the text is set.
        Layout();
        SetMenuTabsVisible(s_menuState, false);
        if (dirty)
        {
            WriteLines();
            Layout(); // the icons' sizes depend on the items
        }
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
            s_rows = enhanced::itemboxscreen::RowsOf(s_slots, s_viewTop, s_view);
        DWORD code = 0;
        if (!enhanced::Guarded([changed] { Update(changed); }, &code))
        {
            s_failed = true;
            enhanced::Log("itembox screen: error: exception 0x%08lX while drawing the list; it is off for this session", code);
            // Don't leave a half-drawn list on the screen.
            enhanced::Guarded([] { SetShown(false); });
        }
    }

    void __fastcall Unit_Loaded(void* self, void* /*edx*/)
    {
        if (self != s_unit)
            return;
        DWORD code = 0;
        bool ok = enhanced::Guarded(
            [] {
                void* gui = reinterpret_cast<void*(__thiscall*)(void*, int)>(kGetResourceGame)(s_unit, 0);
                if (gui == nullptr || (At<uint32_t>(gui, kResourceFlags) & 1) == 0)
                {
                    enhanced::Log("itembox screen: error: %s did not load", kGuiPath);
                    s_failed = true;
                    SetShown(false); // Show() may have shown the unit while the file was loading
                    return;
                }
                reinterpret_cast<void(__thiscall*)(void*, void*, uint32_t, int)>(kSetResourceGame)(
                    s_unit, gui, kGuiHash, 0);
                // As uGUICommonBG_Black does (0x5A0B43).
                reinterpret_cast<void(__thiscall*)(void*, bool)>(s_vtable[kSlotOpen])(s_unit, true);
                s_bound = true;
                enhanced::Log("itembox screen: %s loaded", kGuiPath);
            },
            &code);
        if (!ok)
        {
            s_failed = true;
            enhanced::Log("itembox screen: error: exception 0x%08lX binding %s", code, kGuiPath);
            enhanced::Guarded([] { SetShown(false); });
        }
    }

    bool Create()
    {
        auto base = reinterpret_cast<void* const*>(kBgBlackVtable);
        std::memcpy(s_vtable, base, sizeof(s_vtable));
        s_baseMove = reinterpret_cast<uintptr_t>(base[kSlotMove]);
        s_vtable[kSlotMove] = reinterpret_cast<void*>(&Unit_Move);
        s_vtable[kSlotLoaded] = reinterpret_cast<void*>(&Unit_Loaded);

        void* unit = reinterpret_cast<void*(__cdecl*)()>(kBgBlackNewInstance)();
        if (unit == nullptr)
            return false;
        *reinterpret_cast<void***>(unit) = s_vtable;
        s_unit = unit;

        static const Request request = {kGuiDti, kGuiPath, 0, 0};
        reinterpret_cast<void(__thiscall*)(void*, const Request*)>(kAddResource)(unit, &request);
        reinterpret_cast<void(__thiscall*)(void*, uint32_t)>(kSetPriority)(unit, kPriority);

        At<uint32_t>(unit, kUnitFlags) |= 0x2000;
        void* system = *reinterpret_cast<void**>(kUnit);
        reinterpret_cast<void(__thiscall*)(void*, void*)>(kForceSetup)(system, unit);
        reinterpret_cast<void(__thiscall*)(void*, int, void*, int, int)>(kAddBottom)(system, kGuiLine, unit, 0, 0);
        At<uint32_t>(unit, kUnitFlags) &= ~kUnitShown;
        enhanced::Log("itembox screen: unit created at %p", unit);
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

namespace enhanced::itemboxscreen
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
        const volatile int* menuState = nullptr;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            menuState = s_input.menuState;
            s_input.liveView = nullptr;
            s_input.menuState = nullptr;
            s_input.cursor = nullptr;
            s_input.changed = true;
        }
        Guarded([] { SetShown(false); });
        Guarded([menuState] { SetMenuTabsVisible(menuState, true); });
    }
}
