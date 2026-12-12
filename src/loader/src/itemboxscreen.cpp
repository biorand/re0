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
    constexpr int kListInstance = 1;  // i_panel01: the lines and the cursor band
    constexpr int kFrameInstance = 3; // i_panel02, under it: the backdrop, the sheet, the title and the arrows
    constexpr int kHiddenInstances[] = {2, 4, 5, 6}; // i_cursor_l, i_panel03, i_cursor_r, i_panel04
    constexpr int kBgObject = 1;        // the parent of the texts and icons
    constexpr int kBgShadowObject = 27;
    constexpr int kPageObject = 2;
    constexpr int kNameObjects[8] = {3, 4, 5, 6, 7, 8, 9, 10};
    constexpr int kIconObjects[8] = {11, 13, 15, 17, 19, 21, 23, 25};
    constexpr int kCountObjects[8] = {12, 14, 16, 18, 20, 22, 24, 26};
    // i_panel01: the first five icons draw the lines' items, the next two the band's rules.
    constexpr int kRuleTopIcon = 5;
    constexpr int kRuleBottomIcon = 6;
    // i_panel02: its icons draw the backdrop, the sheet, the title and the arrows; everything else is hidden.
    constexpr int kBackdropIcon = 0;
    constexpr int kSheetIcon = 1;
    constexpr int kTitleIcon = 2;
    constexpr int kArrowUpIcon = 3;
    constexpr int kArrowDownIcon = 4;
    constexpr int kBackdropStripIcon = 5; // the backdrop beside the sheet, over the command list, to the bag
    // Texture ids the list's icons are drawn with: icon01..icon05 (SetIcon swaps the item's icon in).
    constexpr int kIconTexture[kVisibleLines] = {7, 6, 5, 4, 3};
    // Texture 1 (map_00_ID_HQ in the file) is the generator's 1024x512 sheet texture, built from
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
    constexpr int kSequenceStart = 1;

    // The layout, in the GUI's 1280x720 units (origin top left; 1.25 pixels a unit in a 1600x900
    // window), as RE1HD's. RE1HD draws the sheet 535x397 (its ITEMBOX_TOP, CENTER and BOTTOM areas are
    // x 186-721, y 64-460, the band 229-295): rows 66 units high. Here the sheet is 500x441, rows 73
    // high, so that it fits between the tabs and the message bar and ends clear of the bag. It goes over
    // the inventory's left side (the status window, the box window, the partner's panel and the command
    // list), on a black backdrop as RE1HD's frame, with RE1HD's title above it.
    constexpr float kBackdrop[4] = {250.0f, 92.0f, 514.0f, 524.0f};
    constexpr float kBackdropStrip[4] = {760.0f, 192.0f, 55.0f, 424.0f};
    constexpr float kSheetX = 256.0f, kSheetY = 136.0f, kSheetW = 500.0f, kSheetH = 441.0f;
    constexpr float kLineTop = kSheetY + 46.0f * kSheetH / 509.0f; // the first ruled line
    constexpr float kLineHeight = 84.0f * kSheetH / 509.0f;
    constexpr float kColumnX = kSheetX + 142.0f * kSheetW / 718.0f; // the icon column's right edge
    constexpr float kTitle[4] = {kSheetX + (kSheetW - 155.0f) / 2.0f, 102.0f, 155.0f, 26.0f};
    constexpr float kRuleX = kSheetX + 12.0f, kRuleW = kSheetW - 44.0f, kRuleH = 5.0f;
    constexpr float kArrowX = kSheetX + kSheetW - 50.0f;

    // RE0's item icons are 100x80 (200x80 for a two-slot item): drawn 71x57 (92x37) in the column.
    constexpr float kIconRect[4] = {0.0f, 0.0f, 100.0f, 80.0f};
    constexpr float kTwoSlotIconRect[4] = {0.0f, 0.0f, 200.0f, 80.0f};
    constexpr float kNoIconRect[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    constexpr float kIconSize[2] = {71.0f, 57.0f};
    constexpr float kTwoSlotIconSize[2] = {92.0f, 37.0f};
    // The file's font size draws names two thirds as high as RE1HD's. Setting a message's FontSize
    // (0x893C10) breaks the GUI's drawing, so the list's instance is scaled instead, and its objects'
    // places and sizes divided by the scale.
    constexpr float kListScale = 1.45f;

    // Colours (0xAABBGGRR): the names as RE1HD's, its red cursor rules (176, 99, 77 on its screen).
    constexpr uint32_t kColorName = 0xFFD8E8E8;
    constexpr uint32_t kColorRule = 0xFF4D63B0;
    // RE1HD draws the sheet browner than the texture: (0.95, 0.81, 0.78), measured on its screen.
    constexpr uint32_t kColorSheet = 0xFFC8D0F2;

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

    float LineY(int line)
    {
        return kLineTop + kLineHeight * static_cast<float>(line);
    }

    // Everything but the lines' contents, every frame: the sequences animate the objects.
    void Layout()
    {
        for (int index : kHiddenInstances)
            SetInstanceVisible(index, false);
        SetInstanceVisible(kListInstance, true);
        SetInstanceVisible(kFrameInstance, true);
        SetInstancePos(kListInstance, 0.0f, 0.0f);
        SetInstancePos(kFrameInstance, 0.0f, 0.0f);
        SetInstanceColor(kListInstance);
        SetInstanceColor(kFrameInstance);
        SetInstanceScale(kListInstance, kListScale);
        SetInstanceScale(kFrameInstance, 1.0f);
        constexpr float k = kListScale;

        void* list = GetInstance(kListInstance);
        void* frame = GetInstance(kFrameInstance);
        for (void* inst : {list, frame})
        {
            // bg is the parent of the texts and icons: it stays, transparent, at the instance's origin.
            void* bg = GetChild(inst, kBgObject);
            SetObjectPos(bg, 0.0f, 0.0f);
            SetVertexColor(bg, 0x00000000);
            SetObjectVisible(GetChild(inst, kBgShadowObject), false);
            SetObjectVisible(GetChild(inst, kPageObject), false);
        }
        for (int i = 0; i < 8; i++)
        {
            void* name = GetChild(list, kNameObjects[i]);
            void* icon = GetChild(list, kIconObjects[i]);
            void* count = GetChild(list, kCountObjects[i]);
            if (i < kVisibleLines)
            {
                float top = LineY(i);
                SetObjectVisible(name, true);
                SetObjectPos(name, (kColumnX + 18.0f) / k, top / k);
                SetMessageSize(name, (kSheetX + kSheetW - kColumnX - 50.0f) / k, kLineHeight / k);
                SetObjectPriority(name, kPriorityText);
                // A count is the icon's child, placed from the icon's top left; its text is centred in
                // its box: the box is put so that the text sits at the icon's bottom left.
                SetObjectVisible(count, true);
                SetObjectPos(count, -24.0f / k, (kIconSize[1] - 30.0f) / k);
                SetMessageSize(count, 90.0f / k, 30.0f / k);
                SetObjectPriority(count, kPriorityTop);
                SetObjectVisible(icon, true);
                SetObjectPriority(icon, kPriorityText);
                continue;
            }
            SetObjectVisible(name, false);
            SetObjectVisible(count, false);
        }
        float bandTop = LineY(kCursorLine), bandBottom = LineY(kCursorLine + 1);
        const float ruleTop[4] = {kRuleX, bandTop - kRuleH / 2.0f, kRuleW, kRuleH};
        const float ruleBottom[4] = {kRuleX, bandBottom - kRuleH / 2.0f, kRuleW, kRuleH};
        for (auto [index, pos] : {std::pair{kRuleTopIcon, ruleTop}, std::pair{kRuleBottomIcon, ruleBottom}})
        {
            void* rule = GetChild(list, kIconObjects[index]);
            Sprite(rule, kRuleRect, pos, kPriorityTop, k);
            SetVertexColor(rule, kColorRule);
            SetObjectVisible(rule, s_band);
        }

        SetObjectVisible(GetChild(list, kIconObjects[7]), false);

        for (int i = 0; i < 8; i++)
        {
            SetObjectVisible(GetChild(frame, kNameObjects[i]), false);
            SetObjectVisible(GetChild(frame, kCountObjects[i]), false);
            if (i > kBackdropStripIcon)
                SetObjectVisible(GetChild(frame, kIconObjects[i]), false);
        }
        void* backdrop = GetChild(frame, kIconObjects[kBackdropIcon]);
        Sprite(backdrop, kWhiteRect, kBackdrop, kPriorityBackdrop);
        SetVertexColor(backdrop, 0xFF000000);
        void* strip = GetChild(frame, kIconObjects[kBackdropStripIcon]);
        Sprite(strip, kWhiteRect, kBackdropStrip, kPriorityBackdrop);
        SetVertexColor(strip, 0xFF000000);
        const float sheet[4] = {kSheetX, kSheetY, kSheetW, kSheetH};
        void* sheetObj = GetChild(frame, kIconObjects[kSheetIcon]);
        Sprite(sheetObj, kSheetRect, sheet, kPrioritySheet);
        SetVertexColor(sheetObj, kColorSheet);
        Sprite(GetChild(frame, kIconObjects[kTitleIcon]), kTitleRect, kTitle, kPriorityTitle);
        const float up[4] = {kArrowX, kSheetY + 10.0f, 28.0f, 23.0f};
        const float down[4] = {kArrowX, kSheetY + kSheetH - 36.0f, 28.0f, 25.0f};
        void* arrowUp = GetChild(frame, kIconObjects[kArrowUpIcon]);
        void* arrowDown = GetChild(frame, kIconObjects[kArrowDownIcon]);
        Sprite(arrowUp, kArrowUpRect, up, kPriorityTop);
        Sprite(arrowDown, kArrowDownRect, down, kPriorityTop);
        SetObjectVisible(arrowUp, s_more[0]);
        SetObjectVisible(arrowDown, s_more[1]);

        // The lines' icons: their size and place depend on the item.
        for (int i = 0; i < kVisibleLines; i++)
        {
            void* icon = GetChild(list, kIconObjects[i]);
            const float* size = s_twoSlot[i] ? kTwoSlotIconSize : kIconSize;
            SetObjectPos(icon, (kSheetX + (kColumnX - kSheetX - size[0]) / 2.0f) / k, (LineY(i) + (kLineHeight - size[1]) / 2.0f) / k);
            SetTextureSize(icon, size[0] / k, size[1] / k);
        }
    }

    void WriteLines()
    {
        void* list = GetInstance(kListInstance);
        int count = static_cast<int>(s_rows.size());
        int first = count, last = -1;
        for (int i = 0; i < kVisibleLines; i++)
        {
            int index = s_lines[i];
            void* name = GetChild(list, kNameObjects[i]);
            void* icon = GetChild(list, kIconObjects[i]);
            void* countText = GetChild(list, kCountObjects[i]);
            s_twoSlot[i] = false;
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
            SetColor(name, kColorName);
            SetTextureIndex(icon, kIconTexture[i]);
            bool hasIcon = SetIcon(i, r.id);
            s_twoSlot[i] = biorand::itembox::IsTwoSlot(r.id);
            SetIconRect(icon, !hasIcon ? kNoIconRect : s_twoSlot[i] ? kTwoSlotIconRect : kIconRect);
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
