// Item box (biorand/re0#129, #132): a box shared by both characters, opened from any typewriter or
// from item boxes placed in the typewriter rooms.
//
// Mod options, from the mods' mod.ini files (both from the last mod whose mod.ini has item_box):
//   item_box=none|typewriter|box   (default none)
//   allow_leave=0|1                (default 0: the inventory's Leave option is off while there is a box)
//
// The approach and the patch points follow descawed's re0box (github.com/descawed/re0box), which
// supports the same build; the code is our own. Every address below was checked against the Jan 28
// 2025 build and is listed on the Item Box wiki page. All patch sites are checked for their
// original bytes before anything is written; if one differs (another mod got there first), nothing
// is installed.
//
// How it works:
//  * Typewriter. Without an ink ribbon the game shows message 13 and returns to normal play; we let
//    it ask for a choice instead (the patched message ends with <SEL Yes_No>). With a ribbon it shows
//    message 12, patched to <SEL Yes_No_Use>. "Yes" without a ribbon, or "Use" with one, asks for room
//    phase 5 (the inventory) instead of phase 6 (save).
//  * Box (item_box=box). The mod places an item box model in each typewriter room, with an examine
//    zone whose trigger runs the typewriter opcode with bit 0x80 set in its save point. Examined, the
//    box goes straight to the inventory phase; typewriters are vanilla. The box's obstacle subtype
//    (0x9F) is added to the game's table of obstacle collision boxes, so the game keeps characters
//    out of it like any other obstacle.
//  * Box screen. While the box is open, the partner's bag the inventory shows is the box's six-slot
//    view (ItemBox, itembox_logic.h). The cursor handlers of the partner's bag scroll the view when
//    the cursor moves past its first or last row.
//  * Box list (#133), when the mod has RE1HD's other_box GUI: itemboxscreen.cpp shows the whole box
//    over the box window, a page of 8 at a time. In the box window, up and down then go one item and
//    left and right a page (Hook_ListKeys).
//  * Save data. data0.bin is read and written through ISteamRemoteStorage. After the vanilla data we
//    keep re0box's IBOX block, one box per save slot. The slot save copies the live box into its slot,
//    the slot load restores it. With item_box=none, whatever follows the vanilla data is written
//    back unchanged.

#include "guard.h"
#include "hook.h"
#include "itembox_logic.h"
#include "itemboxscreen.h"
#include "save_guard.h"
#include "game/room/sRoomControl.h"
#include "game/save/sSaveManager.h"
#include "loader.h"
#include "log.h"
#include "x86emit.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    namespace ib = enhanced::itembox;
    using enhanced::x86::Emitter;
    using namespace enhanced::x86;

    // --- Game addresses (Jan 28 2025) --------------------------------------------------------------

    // Functions we call.
    constexpr uintptr_t kPlayerManager = 0xDCBF3C;      // sPlayer*; partner character at +0x3C (0x96CD30)
    constexpr size_t kPlayerPartner = 0x3C;
    constexpr uintptr_t kGetBag = 0x50DC70;             // uPlayerBase: Bag* __thiscall(character*)
    constexpr uintptr_t kSetupItemBag = 0x5E7240;       // uGUISubMenu: void __thiscall(menu*): redraws both bags
    constexpr uintptr_t kFXReq = 0x5EECC0;              // uGameGUI::SC_FXReq: int __cdecl(int id)
    constexpr uintptr_t kSubPictReadyButton = 0x5D7550; // sSubMenu: bool __thiscall(*(0xDCEBD0))
    constexpr uintptr_t kInventoryManager = 0xDCEBD0;
    constexpr uintptr_t kRoomControl = 0xDCBEB4;        // sRoomControl*
    constexpr uintptr_t kPushPhase = 0x610E00;          // void __thiscall(sRoomControl*, phase), ret 4
    constexpr uintptr_t kGetFreeNum = 0x4DB480;         // cBaggage: int __thiscall(Bag*)
    constexpr uintptr_t kChangeFlow = 0x5DC170;         // uGUISubMenu: void __thiscall(menu*, int), ret 4
    constexpr uintptr_t kLoadFix = 0x4112B0;            // sArrange: called once when a new game starts
    // MtMemoryStream: __thiscall(stream*, buf, size, flags), ret 0xC
    constexpr uintptr_t kMtMemoryStream = 0x6FA100;
    constexpr uintptr_t kGetScene = 0x526490; // uCharaBase

    // Inventory menu (cInventory, edi in its update).
    constexpr size_t kMenuExchange = 0x28B;          // i8: 0 = exchanging with the partner allowed
    constexpr size_t kMenuPartnerCursor = 0x2BC;     // i32: cursor in the partner's bag
    constexpr size_t kMenuPartnerShown = 0x2CA;      // u8: the partner's bag is on screen
    constexpr size_t kMenuState = 0x294;             // i32: what the menu does (7: the partner's bag's cursor)

    constexpr int kMoveSound = 0x802;
    constexpr uint32_t kFailSound = 0x805;
    constexpr int kInventoryPhase = 5;
    constexpr int kMainPhase = 1; // cRoomPhaseManager::mPhase: the room plays

    // Patch sites. `expect` is the original code.
    struct Site
    {
        const char* name;
        uintptr_t address;
        uint8_t length;
        uint8_t expect[11];
    };

    // Save data (always installed unless re0box is running).
    constexpr Site kSaveRead = {"save read (memory stream over the data0.bin buffer)", 0x8B3755, 11,
                                {0x55, 0x53, 0x8D, 0x4C, 0x24, 0x34, 0xE8, 0xA0, 0x69, 0xE4, 0xFF}};
    constexpr uint8_t kSaveReadName = 0x7C; // the file name at kSaveRead: esp + this
    constexpr Site kSaveWrite = {"save write (ISteamRemoteStorage::FileWrite)", 0x8B3AA1, 7,
                                 {0x50, 0x8B, 0x07, 0x8B, 0xCB, 0xFF, 0xD0}};

    // Item box.
    constexpr Site kGetSubBag = {"get partner bag", 0x4DCA00, 6, {0x83, 0xEC, 0x08, 0x56, 0x8B, 0xF1}};
    constexpr Site kOrganizePartner = {"organize partner bag: partner", 0x4DC775, 5, {0xE8, 0xB6, 0x05, 0x49, 0x00}};
    constexpr Site kOrganizePartnerBag = {"organize partner bag: bag", 0x4DC785, 5, {0xE8, 0xE6, 0x14, 0x03, 0x00}};
    constexpr Site kOrganizeEnd1 = {"organize end 1", 0x4DAF17, 6, {0x83, 0xC4, 0x3C, 0xC2, 0x04, 0x00}};
    constexpr Site kOrganizeEnd2 = {"organize end 2", 0x4DAF2A, 6, {0x83, 0xC4, 0x3C, 0xC2, 0x04, 0x00}};
    constexpr Site kScrollUp = {"cursor up", 0x5E3BDA, 6, {0x0F, 0x8C, 0x2E, 0x15, 0x00, 0x00}};
    constexpr Site kScrollDown = {"cursor down", 0x5E3CA5, 6, {0x0F, 0x8D, 0x63, 0x14, 0x00, 0x00}};
    constexpr Site kScrollLeft = {"cursor left", 0x5E3D61, 8, {0xB9, 0x05, 0x00, 0x00, 0x00, 0x0F, 0x48, 0xC1}};
    constexpr Site kScrollRight = {"cursor right", 0x5E3E6D, 6, {0x83, 0xF8, 0x06, 0x0F, 0x4D, 0xC1}};
    constexpr Site kScrollRightTwo = {"cursor right (two-slot item)", 0x5E3ECA, 10,
                                      {0xC7, 0x87, 0xBC, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
    constexpr Site kHasRibbon = {"typewriter: ink ribbon", 0x57AD69, 7, {0xC7, 0x47, 0x10, 0x00, 0x00, 0x00, 0x40}};
    constexpr Site kNoRibbon = {"typewriter: no ink ribbon", 0x57ADA4, 7, {0xC7, 0x47, 0x10, 0x00, 0x00, 0x00, 0x00}};
    constexpr Site kTypewriterChoice = {"typewriter: choice", 0x57ADF7, 5, {0x83, 0x7C, 0x24, 0x60, 0x01}};
    constexpr Site kTypewriterPhase = {"typewriter: save phase", 0x57AE36, 5, {0xE8, 0xC5, 0x5F, 0x09, 0x00}};
    // Box: the typewriter opcode is about to show its prompt (mov dword [edi+0x10],1.0f).
    constexpr Site kBoxExamine = {"box: typewriter prompt", 0x57AC6E, 7, {0xC7, 0x47, 0x10, 0x00, 0x00, 0x80, 0x3F}};
    // The typewriter's Yes path reads the save point: push ebx; mov bl,[esp+0xF]. Only patched by the Box
    // mode fallback (InstallBoxSavePointFallback); re0box doesn't touch it.
    constexpr Site kYesSavePoint = {"box: Yes save point", 0x57AE02, 5, {0x53, 0x8A, 0x5C, 0x24, 0x0F}};
    static_assert(kYesSavePoint.length == sizeof(ib::kYesSavePointCode) &&
                      [] {
                          for (size_t i = 0; i < sizeof(ib::kYesSavePointCode); i++)
                              if (kYesSavePoint.expect[i] != ib::kYesSavePointCode[i])
                                  return false;
                          return true;
                      }(),
                  "the fallback thunk replays the bytes it replaces");
    // Box: the obstacle collision table of the obstacle setup at 0x4E6CB0, used when the record's
    // flags (+0x67A0) have no bit of 0xF set: cmp dword [0xD88EB8],-1 and mov edi,0xD88EB8. Both are
    // pointed at a copy of the table with an entry for the box.
    constexpr Site kObstacleTableCmp = {"box: obstacle collision table (cmp)", 0x4E6DA0, 7, {0x83, 0x3D, 0xB8, 0x8E, 0xD8, 0x00, 0xFF}};
    constexpr Site kObstacleTableMov = {"box: obstacle collision table (mov)", 0x4E6DA7, 5, {0xBF, 0xB8, 0x8E, 0xD8, 0x00}};
    constexpr uintptr_t kObstacleTable = 0xD88EB8;
    constexpr int kObstacleEntrySize = 0x20;
    constexpr int kMaxObstacleEntries = 64;
    constexpr int kBoxObstacleSubType = 0x9F;
    constexpr Site kMenuOpenAnimation = {"inventory: open animation", 0x5E1EBF, 5, {0xE8, 0xAC, 0xA2, 0xFF, 0xFF}};
    constexpr Site kMenuStart = {"inventory: start", 0x5E1EF6, 6, {0xFF, 0x87, 0x94, 0x02, 0x00, 0x00}};
    constexpr Site kMenuChangeCharacter = {"inventory: change character", 0x5E2F3A, 7,
                                           {0x80, 0xBF, 0xCA, 0x02, 0x00, 0x00, 0x01}};
    constexpr Site kMenuClose = {"inventory: close", 0x5D8D03, 5, {0x8B, 0x46, 0x60, 0x6A, 0x00}};
    constexpr Site kExchangeFreeSlots = {"exchange: partner free slots", 0x5E4204, 5, {0xE8, 0x77, 0x72, 0xEF, 0xFF}};
    constexpr Site kShaftCheck = {"exchange: shaft key check", 0x5E40E3, 5, {0xE8, 0xA8, 0x23, 0xF4, 0xFF}};
    // The end of the inventory manager's setup (0x5D7C60), where it creates its GUI units: the last
    // and dword [eax+0xC],~0x800; ret. The box list's unit is created here too (itemboxscreen.cpp).
    constexpr Site kInventoryUnits = {"inventory: units created", 0x5D7E61, 8,
                                      {0x81, 0x60, 0x0C, 0xFF, 0xF7, 0xFF, 0xFF, 0xC3}};
    // The partner's bag's cursor handler, where it tests the direction keys (ebx: keys pressed, edi:
    // the menu): test ebx,0x10010 (up). With the box list, the keys are remapped first.
    constexpr Site kListKeys = {"partner bag: direction keys", 0x5E3BC5, 6, {0xF7, 0xC3, 0x10, 0x00, 0x01, 0x00}};
    // After the keys, the same handler asks whether the left button was clicked this frame (call 0x5EF9F0:
    // al = [[0xE2E16C]+0x40] & 1, a mask of the buttons pressed this frame). A click on another slot of
    // the box window puts the cursor there; a click on the cursor's slot takes the item (0x5E3FC0, as
    // the confirm key). The list covers that window, so while it is up clicks there do nothing; the keys
    // still work. Optional: if these bytes differ, only the clicks stay on.
    constexpr Site kListMouse = {"partner bag: mouse clicked", 0x5E3EE5, 5, {0xE8, 0x06, 0xBB, 0x00, 0x00}};
    constexpr uintptr_t kMouseClicked = 0x5EF9F0; // bool (): no arguments, only eax changes
    constexpr Site kNewGame = {"new game", 0x41240C, 5, {0xE8, 0x9F, 0xEE, 0xFF, 0xFF}};
    constexpr Site kSaveSlot = {"save slot", 0x6136D9, 6, {0x69, 0xFF, 0x50, 0xC8, 0x01, 0x00}};
    constexpr Site kLoadSlot = {"load slot", 0x6127E1, 6, {0x69, 0xF6, 0x50, 0xC8, 0x01, 0x00}};

    // Leave option (only when allow_leave=0): fail sound instead of the menu sound, and skip the
    // switch to the "leaving item" state (mov [edi+0x294],9 -> jmp short past it).
    constexpr Site kLeaveSound = {"leave: sound", 0x5E39A4, 4, {0x00, 0x08, 0x00, 0x00}};
    constexpr Site kLeaveState = {"leave: state", 0x5E39AD, 10,
                                  {0xC7, 0x87, 0x94, 0x02, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00}};

    // Return and branch targets.
    constexpr uintptr_t kCursorNoMove = 0x5E510E;     // the cursor handlers' "nothing to do" exit
    constexpr uintptr_t kShaftCheckSkip = 0x5E41AD;   // after the shaft key check
    constexpr uintptr_t kTypewriterYes = 0x57AE02;    // the typewriter's "Yes": save point, then phase 6

    constexpr uint8_t kBoxSavePointFlag = 0x80;

    // --- State ---------------------------------------------------------------------------------------

    using ib::Mode;
    using ib::TailMode;

    const char* ModeName(Mode mode)
    {
        return mode == Mode::Typewriter ? "typewriter" : mode == Mode::Box ? "box" : "none";
    }

    Mode s_mode = Mode::None;
    bool s_allowLeave = false;
    bool s_listScreen = false; // the mod has the RE1HD box list (itemboxscreen.cpp)
    bool s_listMouse = false;  // kListMouse is as expected: clicks are turned off under the list
    void* s_menu;              // the inventory menu while the box is open (for the list's cursor)
    bool s_installed = false;

    CRITICAL_SECTION s_lock;
    ib::ItemBox s_box;
    ib::SaveBoxes s_saves;
    // Co-op's capture (CaptureRecord) stores the game into a slot it borrows in memory and puts back: that slot's box
    // record is left as it is (open items day, 16 Dec 2026: the next save wrote the join's box as slot 20's).
    bool s_keepSlotRecords;
    TailMode s_tailMode = TailMode::Passthrough;

    // Read by trampolines.
    volatile uint8_t s_open;
    volatile uint8_t s_hadRibbon;

    bool s_openRequested;
    void* s_boxOwner; // the partner when the box was opened
    int8_t s_savedExchange;

    void* s_realGetPartnerBag; // trampoline to the original function

    // Co-op (ItemBoxSetCloseListener): the box when it opened, and the number of times this PC replaced it.
    std::vector<ib::Item> s_atOpen;
    uint32_t s_generation;
    void (*s_closeListener)(const enhanced::ItemBoxItems&, const enhanced::ItemBoxItems&);
    bool (*s_choiceListener)(bool box);

    // The blank-mirror guard (save_guard.h): this game's copy of data0.bin is the file's (a whole read, or a write
    // that made the file). Set on the save worker, read anywhere.
    std::atomic<bool> s_mirrorRead;

    // The save manager's op now (-1: none yet).
    int32_t CurrentSaveOp()
    {
        auto sm = ::game::save::sSaveManager::m_instance;
        return sm != nullptr && sm->mpSave != nullptr ? sm->mpSave->mOp : -1;
    }

    enhanced::ItemBoxItems ToPairs(const std::vector<ib::Item>& items)
    {
        enhanced::ItemBoxItems out;
        for (const ib::Item& item : items)
            if (!item.Empty() && !item.IsFiller())
                out.emplace_back(item.id, item.count);
        return out;
    }

    struct Lock
    {
        Lock() { EnterCriticalSection(&s_lock); }
        ~Lock() { LeaveCriticalSection(&s_lock); }
        Lock(const Lock&) = delete;
        Lock& operator=(const Lock&) = delete;
    };

    template <typename T>
    T& At(void* base, size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<uint8_t*>(base) + offset);
    }

    void* PartnerCharacter()
    {
        auto player = *reinterpret_cast<uint8_t**>(kPlayerManager);
        return player != nullptr ? *reinterpret_cast<void**>(player + kPlayerPartner) : nullptr;
    }

    // Shows (or updates) the RE1HD box list over the box window, when the mod has it.
    void ShowList()
    {
        if (!s_listScreen || !s_open)
            return;
        const volatile int* cursor = s_menu != nullptr ? &At<int>(s_menu, kMenuPartnerCursor) : nullptr;
        const volatile int* state = s_menu != nullptr ? &At<int>(s_menu, kMenuState) : nullptr;
        enhanced::itemboxscreen::Show(s_box.Slots(), s_box.Top(), s_box.View().items, cursor, state);
    }

    void DrawBags(void* menu)
    {
        reinterpret_cast<void(__thiscall*)(void*)>(kSetupItemBag)(menu);
        ShowList();
    }

    void PlaySound(int id)
    {
        reinterpret_cast<int(__cdecl*)(int)>(kFXReq)(id);
    }

    void LogBox(const char* what)
    {
        auto items = s_box.Contents();
        char text[512];
        size_t pos = 0;
        text[0] = '\0';
        for (size_t i = 0; i < items.size() && pos + 16 < sizeof(text); i++)
        {
            int n = std::snprintf(text + pos, sizeof(text) - pos, i == 0 ? "%d:%d" : " %d:%d", items[i].id, items[i].count);
            if (n < 0)
                break;
            pos += static_cast<size_t>(n);
        }
        enhanced::Log("itembox: %s (%zu slots) [%s]", what, items.size(), text);
    }

    // --- Hook handlers -------------------------------------------------------------------------------

    // Replaces get_partner_bag (0x4DCA00): the box view while the box is open.
    void* __fastcall Hook_GetPartnerBag(void* self, void* /*edx*/)
    {
        if (s_open)
            return &s_box.View();
        return reinterpret_cast<void*(__thiscall*)(void*)>(s_realGetPartnerBag)(self);
    }

    // Replaces, in the partner bag's organize call (0x4DC775), the partner lookup and get_character_bag
    // (0x4DC785, now NOPs): the bag to organize, or null.
    void* __cdecl Hook_BagToOrganize()
    {
        if (s_open)
            return &s_box.View();
        void* partner = PartnerCharacter();
        return partner != nullptr ? reinterpret_cast<void*(__thiscall*)(void*)>(kGetBag)(partner) : nullptr;
    }

    // After the game organized a bag: if it was the box view, take the change into the box.
    void __cdecl Hook_AfterOrganize()
    {
        if (!s_open)
            return;
        Lock lock;
        s_box.SyncFromView();
        ShowList();
    }

    void __cdecl Hook_ScrollUp(void* menu)
    {
        if (!s_open)
            return;
        Lock lock;
        if (!s_box.Scroll(-1))
            return;
        int& cursor = At<int>(menu, kMenuPartnerCursor);
        if (cursor > 0 && cursor < ib::kViewSlots && s_box.View().items[cursor].IsFiller())
            cursor--;
        DrawBags(menu); // after the cursor: the list reads it

        // The "no move" exit doesn't play the cursor sound.
        PlaySound(kMoveSound);
    }

    int __cdecl Hook_ScrollDown(void* menu, int index)
    {
        if (!s_open)
            return index;
        Lock lock;
        bool scrolled = index >= ib::kViewSlots && s_box.Scroll(1);
        if (scrolled)
            index -= 2;
        if (index > 0 && index < ib::kViewSlots && s_box.View().items[index].IsFiller())
            index--;
        if (scrolled)
        {
            // The game writes the cursor when this returns; the list reads it from now.
            At<int>(menu, kMenuPartnerCursor) = index;
            DrawBags(menu);
        }
        return index;
    }

    // The cursor moved left from slot 0.
    int __cdecl Hook_ScrollLeft(void* menu)
    {
        if (!s_open)
            return ib::kViewSlots - 1; // the game wraps around
        Lock lock;
        if (!s_box.Scroll(-1))
            return 0; // the top of the box: stay
        DrawBags(menu);
        return s_box.View().items[1].IsFiller() ? 0 : 1;
    }

    // The cursor moved right (from a one-slot item) to index.
    int __cdecl Hook_ScrollRight(void* menu, int index)
    {
        if (index < ib::kViewSlots)
            return index;
        if (!s_open)
            return 0; // the game wraps around
        Lock lock;
        if (!s_box.Scroll(1))
            return ib::kViewSlots - 1; // the end of the box: stay
        DrawBags(menu);
        return ib::kViewSlots - 2;
    }

    // The cursor moved right from a two-slot item to index (>= 6).
    int __cdecl Hook_ScrollRightTwo(void* menu, int index)
    {
        if (!s_open)
            return 0; // the game wraps around
        Lock lock;
        if (!s_box.Scroll(1))
            return index - 2; // stay
        DrawBags(menu);
        return ib::kViewSlots - 2;
    }

    // Left / right in the box list: the cursor goes a page (eight rows) up or down. The row after the
    // last item stands for the empty slots, where a deposit goes.
    void TurnPage(void* menu, int pages)
    {
        s_box.SyncFromView(); // a change the game made in the view, before reading the slots
        int& cursor = At<int>(menu, kMenuPartnerCursor);
        if (cursor < 0 || cursor >= ib::kViewSlots)
            return;
        auto rows = enhanced::itemboxscreen::RowsOf(s_box.Slots(), s_box.Top(), nullptr);
        enhanced::itemboxscreen::PageTurn turn;
        if (!enhanced::itemboxscreen::TurnPage(rows, s_box.Top(), cursor, pages, turn))
            return;
        s_box.Scroll((turn.top - s_box.Top()) / 2);
        cursor = std::clamp(turn.top + turn.cursor - s_box.Top(), 0, ib::kViewSlots - 1);
        DrawBags(menu);
        PlaySound(kMoveSound);
    }

    // The direction keys in the partner's bag while the box list is shown: the list has one column,
    // so up and down go one item (as left and right do in the game's two-column bag), and left and
    // right turn a page. Returns the keys the game's handler sees.
    uint32_t __cdecl Hook_ListKeys(void* menu, uint32_t keys)
    {
        if (!s_open || !s_listScreen || !enhanced::itemboxscreen::Available())
            return keys;
        namespace list = enhanced::itemboxscreen;
        if ((keys & (list::kKeyUp | list::kKeyDown | list::kKeyLeft | list::kKeyRight)) == 0)
            return keys;
        Lock lock;
        int cursor = At<int>(menu, kMenuPartnerCursor);
        auto rows = list::RowsOf(s_box.Slots(), s_box.Top(), s_box.View().items);
        list::ListKeys remapped = list::RemapListKeys(keys, rows, s_box.Top() + cursor);
        if (remapped.pages != 0)
            TurnPage(menu, remapped.pages);
        return remapped.keys;
    }

    // In place of the click test of the partner's bag (kListMouse): no clicks while the list is up.
    uint32_t __cdecl Hook_ListMouse()
    {
        if (s_open && s_listScreen && enhanced::itemboxscreen::Available())
            return 0;
        return reinterpret_cast<uint8_t(__cdecl*)()>(kMouseClicked)();
    }

    // The typewriter showed its message. Returns nonzero if the game should go on (save or box).
    int __cdecl Hook_TypewriterChoice(int choice)
    {
        bool ribbon = s_hadRibbon != 0;
        // With a ribbon: 1 Yes (save), 2 No, 3 Use (box). Without: 1 Yes (box), 2 No.
        s_openRequested = ribbon ? choice == 3 : choice == 1;
        bool proceed = ribbon ? choice == 1 || choice == 3 : choice == 1;
        // Co-op: the box is one player's at a time (coop/box_sync.h); refused, the choice is a No.
        bool allowed = s_choiceListener == nullptr || s_choiceListener(s_openRequested) || !s_openRequested;
        enhanced::Log("itembox: typewriter choice %d (%s ink ribbon): %s", choice, ribbon ? "with" : "without",
                     !allowed ? "the box, refused (co-op: the other player has it)" : s_openRequested ? "open the box" : proceed ? "save" : "cancel");
        if (!allowed)
        {
            s_openRequested = false;
            return 0;
        }
        return proceed ? 1 : 0;
    }

    // The typewriter is about to ask for the save phase. Returns nonzero to ask for the inventory instead.
    int __cdecl Hook_TypewriterOpenBox()
    {
        if (!s_openRequested)
            return 0;
        s_openRequested = false;
        void* inventory = *reinterpret_cast<void**>(kInventoryManager);
        if (inventory == nullptr)
        {
            enhanced::Log("itembox: error: no inventory manager; the box is not opened");
            return 0;
        }
        reinterpret_cast<bool(__thiscall*)(void*)>(kSubPictReadyButton)(inventory);
        Lock lock;
        s_box.Open();
        s_atOpen = s_box.Contents();
        s_open = 1;
        LogBox("opened");
        return 1;
    }

    // Box: the typewriter opcode, about to prompt, with its save point operand. Returns nonzero when the
    // operand is a box's (bit 0x80): open the box rather than prompt.
    int __cdecl Hook_BoxExamine(int savePoint)
    {
        if ((savePoint & kBoxSavePointFlag) == 0)
            return 0;
        s_openRequested = true;
        enhanced::Log("itembox: box examined (save point %d)", savePoint & ~kBoxSavePointFlag);
        return 1;
    }

    // The inventory's open animation: show the partner's side (the box) rather than the partner panel.
    int __cdecl Hook_MenuOpenAnimation(void* menu)
    {
        if (!s_open)
            return 0;
        At<uint8_t>(menu, kMenuPartnerShown) = 1;
        return 1;
    }

    void __cdecl Hook_MenuStart(void* menu)
    {
        if (!s_open)
            return;
        // The character at the typewriter can always use the box, even alone or with the partner
        // elsewhere. Keep the game's own setting for the other character (see Hook_ChangeCharacter).
        s_savedExchange = At<int8_t>(menu, kMenuExchange);
        At<int8_t>(menu, kMenuExchange) = 0;
        s_boxOwner = PartnerCharacter();
        Lock lock;
        s_menu = menu;
        ShowList();
    }

    void __cdecl Hook_ChangeCharacter(void* menu)
    {
        if (!s_open)
            return;
        At<int8_t>(menu, kMenuExchange) = PartnerCharacter() == s_boxOwner ? 0 : s_savedExchange;
    }

    // The box is closed without the inventory's close (a new game or a loaded save; the inventory isn't
    // open then): forget the menu and hide the list. Under the lock.
    void CloseList()
    {
        s_open = 0;
        s_menu = nullptr;
        if (s_listScreen)
            enhanced::itemboxscreen::Hide();
    }

    void __cdecl Hook_MenuClose()
    {
        if (!s_open)
            return;
        enhanced::ItemBoxItems atOpen, atClose;
        {
            Lock lock;
            s_open = 0;
            s_menu = nullptr;
            s_box.Close();
            if (s_listScreen)
                enhanced::itemboxscreen::Hide();
            LogBox("closed");
            atOpen = ToPairs(s_atOpen);
            atClose = ToPairs(s_box.Contents());
        }
        if (s_closeListener)
            s_closeListener(atOpen, atClose);
    }

    // The exchange checks the free slots of both bags. Before a two-slot item goes into the box, make a
    // free row in the view for it.
    int __cdecl Hook_ExchangeFreeSlots(void* bag, void* menu, int playerItemSize)
    {
        if (s_open && bag == &s_box.View() && playerItemSize == 2)
        {
            Lock lock;
            int& cursor = At<int>(menu, kMenuPartnerCursor);
            ib::Bag before = s_box.View();
            int top = s_box.Top();
            cursor = s_box.MakeRoomForTwoSlot(cursor);
            if (top != s_box.Top() || std::memcmp(&before, &s_box.View(), sizeof(before)) != 0)
            {
                enhanced::Log("itembox: made room for a two-slot item (view at slot %d, cursor %d)", s_box.Top(), cursor);
                DrawBags(menu);
            }
        }
        return reinterpret_cast<int(__thiscall*)(void*)>(kGetFreeNum)(bag);
    }

    void __cdecl Hook_NewGame()
    {
        Lock lock;
        CloseList();
        s_box.SetContents({});
        s_generation++;
        enhanced::Log("itembox: new game, box emptied");
    }

    void __cdecl Hook_SaveSlot(int slot)
    {
        if (slot < 0 || slot >= ib::kSaveSlots)
            return;
        if (s_keepSlotRecords)
        {
            enhanced::Log("itembox: slot %d stored by a co-op capture (a slot borrowed in memory): its box record kept", slot);
            return;
        }
        Lock lock;
        s_saves.slots[static_cast<size_t>(slot)] = s_box.Contents();
        if (s_tailMode != TailMode::Boxes)
            enhanced::Log("itembox: save slot %d; the box is NOT written: data0.bin has data we can't read", slot);
        char what[48];
        std::snprintf(what, sizeof(what), "saved to slot %d", slot);
        LogBox(what);
    }

    void __cdecl Hook_LoadSlot(int slot)
    {
        if (slot < 0 || slot >= ib::kSaveSlots)
            return;
        Lock lock;
        CloseList();
        std::vector<ib::Item> items = s_saves.slots[static_cast<size_t>(slot)];
        if (size_t dropped = ib::DropInvalidItems(items))
            enhanced::Log("itembox: slot %d: dropped %zu items with an unknown id or a negative count", slot, dropped);
        s_box.SetContents(items);
        s_generation++;
        char what[48];
        std::snprintf(what, sizeof(what), "loaded from slot %d", slot);
        LogBox(what);
    }

    // A file was read into buf through the save code (the name is the game's own buffer). For data0.bin,
    // returns the size the game should see: the vanilla data only. Other files are left alone.
    uint32_t __cdecl Hook_SaveRead(const char* name, const uint8_t* buf, uint32_t size)
    {
        if (!ib::IsSaveFile(name))
        {
            enhanced::Log("itembox: read %s (%u bytes): not the save file, left alone", name != nullptr ? name : "?", size);
            return size;
        }
        int32_t op = CurrentSaveOp();
        if (enhanced::saveguard::ReadFillsMirror(op, size))
        {
            if (!s_mirrorRead.exchange(true))
                enhanced::Log("itembox: save guard: data0.bin read whole (op %d, %u bytes): this game's copy is the file's", op, size);
        }
        else
            enhanced::Log("itembox: save guard: data0.bin read by op %d (%u bytes): not a whole read into the copy", op, size);
        Lock lock;
        ib::ReadOutcome read = ib::ReadSave(s_mode, buf, size, s_saves);
        s_tailMode = read.tailMode;
        if (buf == nullptr || size <= ib::kVanillaSaveSize)
            enhanced::Log("itembox: read save data (%u bytes, no box data)", size);
        else if (s_mode == Mode::None)
            enhanced::Log("itembox: read save data; %zu bytes after the vanilla data kept as they are (item box off)",
                         s_saves.trailing.size());
        else if (read.result == ib::ParseResult::Ok)
        {
            int used = 0;
            for (const auto& slot : s_saves.slots)
                used += slot.empty() ? 0 : 1;
            enhanced::Log("itembox: read save data; IBOX block with %d non-empty boxes, %zu bytes after it", used,
                         s_saves.trailing.size());
        }
        else if (read.result == ib::ParseResult::Invalid)
            // Never destroy data we don't understand: keep it, and don't save boxes this session.
            enhanced::Log("itembox: error: %zu bytes after the vanilla save data are not an IBOX block; "
                         "they are kept, and boxes are not saved this session", s_saves.trailing.size());
        return static_cast<uint32_t>(read.gameSize);
    }

    using FileWriteFn = bool(__thiscall*)(void* self, const char* name, const void* data, int32_t size);

    // Replaces the game's ISteamRemoteStorage::FileWrite call for data0.bin.
    bool __stdcall Hook_SaveWrite(void* storage, const char* name, const void* data, int32_t size)
    {
        auto fileWrite = (*reinterpret_cast<FileWriteFn**>(storage))[0];
        if (ib::IsSaveFile(name))
        {
            // The blank-mirror guard (save_guard.h): a whole write from a game that never read the file would replace it.
            bool read = s_mirrorRead.load();
            int exists = -1;
            if (!read)
            {
                using FileExistsFn = bool(__thiscall*)(void* self, const char* name);
                constexpr size_t kFileExists = 10; // ISteamRemoteStorage012
                exists = (*reinterpret_cast<FileExistsFn**>(storage))[kFileExists](storage, name) ? 1 : 0;
            }
            if (enhanced::saveguard::Decide(read, exists) == enhanced::saveguard::Verdict::Refuse)
            {
                enhanced::Log("itembox: save guard: a write of %s (%d bytes, op %d) REFUSED: this game never read the file, "
                             "and its copy is blank (every slot and the system data would be replaced)",
                             name, size, CurrentSaveOp());
                return false;
            }
            if (!read)
                enhanced::Log("itembox: save guard: %s written without a read: there is no file yet (op %d)", name, CurrentSaveOp());
        }
        if (!ib::IsVanillaSaveWrite(name, data, size))
        {
            bool ok = fileWrite(storage, name, data, size);
            if (ok && ib::IsSaveFile(name))
                s_mirrorRead = true;
            return ok;
        }

        std::vector<uint8_t> tail;
        {
            Lock lock;
            tail = ib::TailToWrite(s_tailMode, s_saves);
        }
        if (tail.empty())
        {
            bool ok = fileWrite(storage, name, data, size);
            if (ok)
                s_mirrorRead = true; // the file is this copy now
            return ok;
        }

        std::vector<uint8_t> file(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        file.insert(file.end(), tail.begin(), tail.end());
        bool ok = fileWrite(storage, name, file.data(), static_cast<int32_t>(file.size()));
        if (ok)
            s_mirrorRead = true;
        enhanced::Log("itembox: wrote %s: %d + %zu bytes (%s)%s", name != nullptr ? name : "?", size, tail.size(),
                     s_tailMode == TailMode::Boxes ? "IBOX" : "kept as read", ok ? "" : " FAILED");
        return ok;
    }

    // --- Installation ---------------------------------------------------------------------------------

    // Executable memory for the trampolines.
    struct Arena
    {
        uint8_t* base = nullptr;
        size_t size = 0;
        size_t used = 0;

        bool Init(size_t bytes)
        {
            base = static_cast<uint8_t*>(VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            size = base != nullptr ? bytes : 0;
            return base != nullptr;
        }

        Emitter Begin() { return Emitter(base + used, size - used, reinterpret_cast<uintptr_t>(base + used)); }

        // Keeps what e wrote. Returns its start address, or 0 if it didn't fit.
        uintptr_t Commit(const Emitter& e)
        {
            if (e.Overflowed())
                return 0;
            uintptr_t start = e.Start();
            used += (e.Size() + 15) & ~static_cast<size_t>(15);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(start), e.Size());
            return start;
        }
    } s_arena;

    template <typename F>
    uintptr_t Fn(F f)
    {
        return reinterpret_cast<uintptr_t>(f);
    }

    // optional: a site the item box works without; a mismatch is a note, not an error.
    bool CheckSite(const Site& site, bool optional = false)
    {
        if (std::memcmp(reinterpret_cast<const void*>(site.address), site.expect, site.length) == 0)
            return true;
        char found[3 * 11 + 1] = {};
        auto p = reinterpret_cast<const uint8_t*>(site.address);
        for (int i = 0; i < site.length; i++)
            std::snprintf(found + i * 3, 4, "%02X ", p[i]);
        enhanced::Log("itembox: %s: unexpected code at 0x%08X (%s): %s", optional ? "note" : "error",
                     static_cast<unsigned>(site.address), site.name, found);
        return false;
    }

    struct Patch
    {
        const Site* site;
        uint8_t bytes[11];
    };

    // Patch site with a jmp (or call) to target.
    Patch Branch(const Site& site, uintptr_t target, bool call)
    {
        Patch p{&site, {}};
        BranchAt(p.bytes, site.length, site.address, target, call);
        return p;
    }

    // Writes a trampoline with build(e), returns its address (0 on overflow).
    template <typename Build>
    uintptr_t Trampoline(Build build)
    {
        Emitter e = s_arena.Begin();
        build(e);
        return s_arena.Commit(e);
    }

    // pushad; push <reg>; call fn; add esp,4; popad
    void CallPreserving(Emitter& e, uintptr_t fn, int argReg = -1)
    {
        e.Pushad();
        if (argReg >= 0)
            e.Push(static_cast<Reg>(argReg));
        e.Call(fn);
        if (argReg >= 0)
            e.AddEsp(4);
        e.Popad();
    }

    void BuildSavePatches(std::vector<Patch>& patches, bool& ok)
    {
        // Save read: after GetFileSize/FileRead, ebx = buffer, ebp = size; `push 1` is already on the
        // stack, and the file name (a char buffer the reads used, [esp+0x70] before the three pushes)
        // is at [esp+0x7C]. size = Hook_SaveRead(name, ebx, ebp); then the original stream setup with
        // that size.
        uintptr_t t = Trampoline([](Emitter& e) {
            e.Push(Ebp);
            e.Push(Ebx);
            e.LeaEcxEsp(kSaveReadName + 8);
            e.Push(Ecx);
            e.Call(Fn(&Hook_SaveRead));
            e.AddEsp(12);
            e.Push(Eax);
            e.Push(Ebx);
            e.LeaEcxEsp(0x34);
            e.Call(kMtMemoryStream);
            e.Jmp(kSaveRead.address + kSaveRead.length);
        });
        ok &= t != 0;
        patches.push_back(Branch(kSaveRead, t, false));

        // Save write: `push size; push data` are on the stack, eax = file name, ebx = the interface.
        // Hook_SaveWrite(ebx, eax, data, size) is stdcall and returns to the instruction after the call.
        t = Trampoline([](Emitter& e) {
            e.Push(Eax);
            e.Push(Ebx);
            e.PushImm(static_cast<uint32_t>(kSaveWrite.address + kSaveWrite.length));
            e.Jmp(Fn(&Hook_SaveWrite));
        });
        ok &= t != 0;
        patches.push_back(Branch(kSaveWrite, t, false));
    }

    void BuildBoxPatches(std::vector<Patch>& patches, bool& ok)
    {
        auto add = [&](const Site& site, uintptr_t t, bool call) {
            ok &= t != 0;
            patches.push_back(Branch(site, t, call));
        };

        // get_partner_bag: whole function. The original runs from a trampoline with its first 6 bytes.
        s_realGetPartnerBag = reinterpret_cast<void*>(Trampoline([](Emitter& e) {
            e.Bytes(kGetSubBag.expect, kGetSubBag.length);
            e.Jmp(kGetSubBag.address + kGetSubBag.length);
        }));
        ok &= s_realGetPartnerBag != nullptr;
        patches.push_back(Branch(kGetSubBag, Fn(&Hook_GetPartnerBag), false));

        // Organizing the partner's bag: the bag comes from Hook_BagToOrganize; get_character_bag is gone.
        patches.push_back(Branch(kOrganizePartner, Fn(&Hook_BagToOrganize), true));
        {
            Patch nop{&kOrganizePartnerBag, {}};
            std::memset(nop.bytes, 0x90, kOrganizePartnerBag.length);
            patches.push_back(nop);
        }

        // The end of organize (both exits): add esp,0x3C; ret 4.
        uintptr_t t = Trampoline([](Emitter& e) {
            CallPreserving(e, Fn(&Hook_AfterOrganize));
            e.AddEsp(0x3C);
            e.Ret(4);
        });
        add(kOrganizeEnd1, t, false);
        patches.push_back(Branch(kOrganizeEnd2, t, false));

        // Cursor up from the first row (jl taken): Hook_ScrollUp(edi), then the original target.
        t = Trampoline([](Emitter& e) {
            CallPreserving(e, Fn(&Hook_ScrollUp), Edi);
            e.Jmp(kCursorNoMove);
        });
        ok &= t != 0;
        {
            Patch p{&kScrollUp, {}};
            JccAt(p.bytes, kScrollUp.length, kScrollUp.address, Jl, t);
            patches.push_back(p);
        }

        // Cursor down: eax = new index. eax = Hook_ScrollDown(edi, eax); if eax >= 6, no move.
        t = Trampoline([](Emitter& e) {
            e.Push(Ecx);
            e.Push(Edx);
            e.Push(Eax);
            e.Push(Edi);
            e.Call(Fn(&Hook_ScrollDown));
            e.AddEsp(8);
            e.Pop(Edx);
            e.Pop(Ecx);
            e.CmpEaxImm8(ib::kViewSlots);
            e.Jcc(Jge, kCursorNoMove);
            e.Jmp(kScrollDown.address + kScrollDown.length);
        });
        add(kScrollDown, t, false);

        // Cursor left: eax = index - 1, flags from the dec. If negative, eax = Hook_ScrollLeft(edi).
        t = Trampoline([](Emitter& e) {
            size_t done = e.JccForward(Jns);
            e.Push(Edx);
            e.Push(Edi);
            e.Call(Fn(&Hook_ScrollLeft));
            e.AddEsp(4);
            e.Pop(Edx);
            e.Bind(done);
            e.MovRegImm(Ecx, 5);
            e.Jmp(kScrollLeft.address + kScrollLeft.length);
        });
        add(kScrollLeft, t, false);

        // Cursor right: eax = index + 1, ecx = 0. eax = Hook_ScrollRight(edi, eax).
        t = Trampoline([](Emitter& e) {
            e.Push(Ecx);
            e.Push(Edx);
            e.Push(Eax);
            e.Push(Edi);
            e.Call(Fn(&Hook_ScrollRight));
            e.AddEsp(8);
            e.Pop(Edx);
            e.Pop(Ecx);
            e.Jmp(kScrollRight.address + kScrollRight.length);
        });
        add(kScrollRight, t, false);

        // Cursor right past the end from a two-slot item: [edi+0x2BC] = Hook_ScrollRightTwo(edi, [edi+0x2BC]).
        t = Trampoline([](Emitter& e) {
            e.Push(Eax);
            e.Push(Ecx);
            e.Push(Edx);
            e.PushMem(Edi, static_cast<int32_t>(kMenuPartnerCursor));
            e.Push(Edi);
            e.Call(Fn(&Hook_ScrollRightTwo));
            e.AddEsp(8);
            e.MovMemReg(Edi, static_cast<int32_t>(kMenuPartnerCursor), Eax);
            e.Pop(Edx);
            e.Pop(Ecx);
            e.Pop(Eax);
            e.Jmp(kScrollRightTwo.address + kScrollRightTwo.length);
        });
        add(kScrollRightTwo, t, false);

        // Typewriter with / without an ink ribbon: remember which, and wait for a choice either way
        // (state 2.0f; without a ribbon the game would set 0). Only with item_box=typewriter.
        for (const Site* site : {&kHasRibbon, &kNoRibbon})
        {
            if (s_mode != Mode::Typewriter)
                break;
            bool ribbon = site == &kHasRibbon;
            t = Trampoline([&](Emitter& e) {
                e.MovByteAbs(reinterpret_cast<uintptr_t>(&s_hadRibbon), ribbon ? 1 : 0);
                e.MovMemImm(Edi, 0x10, 0x40000000);
                e.Jmp(site->address + site->length);
            });
            add(*site, t, false);
        }

        // Typewriter choice: replaces `cmp dword [esp+0x60],1` (then jne cancel). ZF set = go on.
        if (s_mode == Mode::Typewriter)
        {
            t = Trampoline([](Emitter& e) {
                e.Push(Eax);
                e.Push(Ecx);
                e.Push(Edx);
                e.PushEspDisp(0x60 + 4 + 12);
                e.Call(Fn(&Hook_TypewriterChoice));
                e.AddEsp(4);
                e.CmpEaxImm8(1);
                e.Pop(Edx);
                e.Pop(Ecx);
                e.Pop(Eax);
                e.Ret();
            });
            add(kTypewriterChoice, t, true);
        }

        // Box examined: Hook_BoxExamine(save point operand, [esp+0xB]). If it is a box's, clear the flag and
        // take the typewriter's "Yes" path (save point, then the phase request below opens the box).
        if (s_mode == Mode::Box)
        {
            t = Trampoline([](Emitter& e) {
                e.Pushad();
                const uint8_t movzx[] = {0x0F, 0xB6, 0x44, 0x24, 0x20 + 0x0B}; // movzx eax, byte [esp+0x2B]
                e.Bytes(movzx, sizeof(movzx));
                e.Push(Eax);
                e.Call(Fn(&Hook_BoxExamine));
                e.AddEsp(4);
                e.Test(Eax);
                e.Popad();
                size_t prompt = e.JccForward(Jz);
                const uint8_t clear[] = {0x80, 0x64, 0x24, 0x0B, 0x7F}; // and byte [esp+0xB], 0x7F
                e.Bytes(clear, sizeof(clear));
                e.Jmp(kTypewriterYes);
                e.Bind(prompt);
                e.MovMemImm(Edi, 0x10, 0x3F800000);
                e.Jmp(kBoxExamine.address + kBoxExamine.length);
            });
            add(kBoxExamine, t, false);

            // The box's collision: a copy of the game's table with an entry for subtype 0x9F.
            // Entry: s32 subtype, then max.x, min.x, max.y, min.y, max.z, min.z in the obstacle's own space
            // (up is -y, as in the game's entries), and at +0x1C a u8 shape (4, as most of them). The bounds
            // are the half-size model's: 70 long, 43 high, z -25..20.5 (the size a mod's box placement assumes).
            alignas(16) static uint8_t table[(kMaxObstacleEntries + 2) * kObstacleEntrySize];
            int n = 0;
            auto game = reinterpret_cast<const uint8_t*>(kObstacleTable);
            while (n < kMaxObstacleEntries && *reinterpret_cast<const int32_t*>(game + n * kObstacleEntrySize) != -1)
            {
                std::memcpy(table + n * kObstacleEntrySize, game + n * kObstacleEntrySize, kObstacleEntrySize);
                n++;
            }
            uint8_t* box = table + n * kObstacleEntrySize;
            const int32_t sub = kBoxObstacleSubType;
            const float bounds[6] = {35.0f, -35.0f, 0.0f, -43.0f, 21.0f, -25.0f};
            std::memcpy(box, &sub, 4);
            std::memcpy(box + 4, bounds, sizeof(bounds));
            box[0x1C] = 4;
            const int32_t end = -1;
            std::memcpy(table + (n + 1) * kObstacleEntrySize, &end, 4);

            const auto address = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(table));
            Patch cmp{&kObstacleTableCmp, {0x83, 0x3D}};
            std::memcpy(cmp.bytes + 2, &address, 4);
            cmp.bytes[6] = 0xFF;
            patches.push_back(cmp);
            Patch mov{&kObstacleTableMov, {0xBF}};
            std::memcpy(mov.bytes + 1, &address, 4);
            patches.push_back(mov);
        }

        // Typewriter save phase: request the inventory phase instead when the box was chosen.
        t = Trampoline([](Emitter& e) {
            e.Pushad();
            e.Call(Fn(&Hook_TypewriterOpenBox));
            e.Test(Eax);
            e.Popad();
            size_t go = e.JccForward(Jz);
            e.MovEspDispImm(4, kInventoryPhase);
            e.Bind(go);
            e.Jmp(kPushPhase);
        });
        add(kTypewriterPhase, t, true);

        // Inventory open animation (ecx = edi = menu, arg 4 = partner panel): arg 1 shows the partner's
        // bag, i.e. the box.
        t = Trampoline([](Emitter& e) {
            e.Pushad();
            e.Push(Edi);
            e.Call(Fn(&Hook_MenuOpenAnimation));
            e.AddEsp(4);
            e.Test(Eax);
            e.Popad();
            size_t go = e.JccForward(Jz);
            e.MovEspDispImm(4, 1);
            e.Bind(go);
            e.Jmp(kChangeFlow);
        });
        add(kMenuOpenAnimation, t, true);

        t = Trampoline([](Emitter& e) {
            CallPreserving(e, Fn(&Hook_MenuStart), Edi);
            e.Bytes(kMenuStart.expect, kMenuStart.length);
            e.Jmp(kMenuStart.address + kMenuStart.length);
        });
        add(kMenuStart, t, false);

        t = Trampoline([](Emitter& e) {
            CallPreserving(e, Fn(&Hook_ChangeCharacter), Edi);
            e.Bytes(kMenuChangeCharacter.expect, kMenuChangeCharacter.length);
            e.Jmp(kMenuChangeCharacter.address + kMenuChangeCharacter.length);
        });
        add(kMenuChangeCharacter, t, false);

        t = Trampoline([](Emitter& e) {
            CallPreserving(e, Fn(&Hook_MenuClose));
            e.Bytes(kMenuClose.expect, kMenuClose.length);
            e.Jmp(kMenuClose.address + kMenuClose.length);
        });
        add(kMenuClose, t, false);

        // Exchange: `call count_free_slots` with ecx = the partner's bag; the player's item size is at
        // [esp+0x20] at the call (+4 for our return address).
        t = Trampoline([](Emitter& e) {
            e.PushEspDisp(0x20 + 4);
            e.Push(Edi);
            e.Push(Ecx);
            e.Call(Fn(&Hook_ExchangeFreeSlots));
            e.AddEsp(12);
            e.Ret();
        });
        add(kExchangeFreeSlots, t, true);

        // The check that keeps both shaft keys from one character reads the partner (ecx), which is
        // null when the box is used alone. Skip it while the box is open.
        t = Trampoline([](Emitter& e) {
            e.Test(Ecx);
            size_t skip1 = e.JccForward(Jz);
            e.CmpByteAbs(reinterpret_cast<uintptr_t>(&s_open), 0);
            size_t skip2 = e.JccForward(Jnz);
            e.Jmp(kGetScene);
            e.Bind(skip1);
            e.Bind(skip2);
            e.AddEsp(4);
            e.Jmp(kShaftCheckSkip);
        });
        add(kShaftCheck, t, true);

        // New game: empty the box.
        t = Trampoline([](Emitter& e) {
            e.Push(Ecx);
            e.Call(Fn(&Hook_NewGame));
            e.Pop(Ecx);
            e.Jmp(kLoadFix);
        });
        add(kNewGame, t, true);

        // Slot save (edi = slot) and slot load (esi = slot), before `imul reg,reg,0x1C850`.
        t = Trampoline([](Emitter& e) {
            CallPreserving(e, Fn(&Hook_SaveSlot), Edi);
            e.Bytes(kSaveSlot.expect, kSaveSlot.length);
            e.Jmp(kSaveSlot.address + kSaveSlot.length);
        });
        add(kSaveSlot, t, false);
        t = Trampoline([](Emitter& e) {
            CallPreserving(e, Fn(&Hook_LoadSlot), Esi);
            e.Bytes(kLoadSlot.expect, kLoadSlot.length);
            e.Jmp(kLoadSlot.address + kLoadSlot.length);
        });
        add(kLoadSlot, t, false);

        if (s_listScreen)
        {
            t = Trampoline([](Emitter& e) {
                e.Bytes(kInventoryUnits.expect, kInventoryUnits.length - 1);
                CallPreserving(e, Fn(&enhanced::itemboxscreen::CreateUnit));
                e.Ret();
            });
            add(kInventoryUnits, t, false);

            // ebx = Hook_ListKeys(edi, ebx), then the original test.
            t = Trampoline([](Emitter& e) {
                e.Push(Eax);
                e.Push(Ecx);
                e.Push(Edx);
                e.Push(Ebx);
                e.Push(Edi);
                e.Call(Fn(&Hook_ListKeys));
                e.AddEsp(8);
                e.Byte(0x8B); // mov ebx, eax
                e.Byte(0xD8);
                e.Pop(Edx);
                e.Pop(Ecx);
                e.Pop(Eax);
                e.Bytes(kListKeys.expect, kListKeys.length);
                e.Jmp(kListKeys.address + kListKeys.length);
            });
            add(kListKeys, t, false);

            // A call: eax = Hook_ListMouse(), ecx and edx kept (the game's function changes only eax).
            if (s_listMouse)
            {
                t = Trampoline([](Emitter& e) {
                    e.Push(Ecx);
                    e.Push(Edx);
                    e.Call(Fn(&Hook_ListMouse));
                    e.Pop(Edx);
                    e.Pop(Ecx);
                    e.Ret();
                });
                add(kListMouse, t, true);
            }
        }

        if (!s_allowLeave)
        {
            Patch sound{&kLeaveSound, {}};
            std::memcpy(sound.bytes, &kFailSound, 4);
            patches.push_back(sound);
            Patch state{&kLeaveState, {0xEB, 0x08}};
            std::memcpy(state.bytes + 2, kLeaveState.expect + 2, kLeaveState.length - 2);
            patches.push_back(state);
        }
    }

    // item_box=, allow_leave= from the mods' mod.ini files: both from the last mod whose mod.ini has item_box.
    void LoadSettings()
    {
        std::string mode;
        const wchar_t* modName = nullptr;
        if (!enhanced::FindModSettingInGroup("item_box", "item_box", mode, &modName))
            return;
        // Both keys from the mod that gives item_box, so two mods can't mix.
        enhanced::LogW(L"itembox: item_box, allow_leave from the mod.ini of %s", modName);
        std::string text = "item_box=" + mode + "\n";
        std::string leave;
        if (enhanced::FindModSettingInGroup("item_box", "allow_leave", leave))
            text += "allow_leave=" + leave + "\n";

        ib::Settings settings = ib::ParseSettings(text);
        for (const std::string& error : settings.errors)
            enhanced::Log("itembox: %s", error.c_str());
        s_mode = settings.mode;
        s_allowLeave = settings.allowLeave;
        s_listScreen = enhanced::HasModFile(L"nativePC\\id\\e_rom\\common\\gui\\sub\\other_box.gui");
        if (s_listScreen)
            enhanced::Log("itembox: the mod has the RE1HD box list (other_box.gui)");
    }

    // Box mode without the item box hooks (re0box loaded, game code differs, or an install failure): the
    // boxes' room scripts still run `save_point (id | 0x80)`, and the game would store 0x81-0x8D as the
    // save's location. Mask the flag where the Yes path reads the save point (0x57AE02). The prompt site
    // doesn't do: save_point re-reads its operand into [esp+0xB] every frame and skips the prompt site on
    // the later frames, so Yes would still read the flagged byte. Examining a box is then the room's
    // typewriter with its own save point. Returns whether the patch is in.
    bool InstallBoxSavePointFallback()
    {
        static bool installed = false;
        if (installed)
            return true;
        if (s_mode != Mode::Box ||
            std::memcmp(reinterpret_cast<const void*>(kYesSavePoint.address), kYesSavePoint.expect, kYesSavePoint.length) != 0)
            return false;
        auto code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (code == nullptr)
            return false;
        Emitter e(code, 64, reinterpret_cast<uintptr_t>(code));
        ib::EmitBoxSavePointMask(e, kYesSavePoint.address + kYesSavePoint.length);
        if (e.Overflowed())
        {
            VirtualFree(code, 0, MEM_RELEASE);
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), code, e.Size());
        Patch p = Branch(kYesSavePoint, reinterpret_cast<uintptr_t>(code), false);
        installed = enhanced::WriteMemory(reinterpret_cast<void*>(kYesSavePoint.address), p.bytes, kYesSavePoint.length);
        if (!installed)
            VirtualFree(code, 0, MEM_RELEASE);
        return installed;
    }

    // re0box hooks the same code. If it runs, leave everything to it.
    bool Re0BoxRunning()
    {
        wchar_t path[MAX_PATH * 2];
        bool file = enhanced::FormatPath(path, L"%s\\scripts\\re0box.asi", enhanced::GameDir()) &&
                    GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
        bool loaded = GetModuleHandleW(L"re0box.asi") != nullptr || GetModuleHandleW(L"re0box.dll") != nullptr;
        if (loaded)
        {
            enhanced::Log("itembox: re0box is loaded; it provides the item box and its save data, so Enhanced "
                         "installs no item box or save hooks");
            return true;
        }
        if (file)
            enhanced::Log("itembox: found scripts\\re0box.asi, but it is not loaded (Enhanced's dinput8.dll replaces "
                         "the ASI loader it needs); Enhanced provides the item box");
        return false;
    }
}

namespace enhanced
{
    void InstallItemBox()
    {
        InitializeCriticalSection(&s_lock);
        LoadSettings();
        Log("itembox: item_box=%s allow_leave=%d", ModeName(s_mode), s_allowLeave ? 1 : 0);
        s_tailMode = s_mode != Mode::None ? TailMode::Boxes : TailMode::Passthrough;

        if (Re0BoxRunning())
        {
            if (s_mode == Mode::Typewriter)
                Log("itembox: note: this mod's typewriter messages offer Enhanced's box; with re0box loaded, "
                    "re0box handles the typewriter");
            else if (s_mode == Mode::Box)
                Log("itembox: note: with re0box loaded, the boxes in the typewriter rooms are typewriters (%s)",
                    InstallBoxSavePointFallback() ? "save point fixed" : "error: their save point could not be fixed");
            return;
        }

        std::vector<const Site*> sites = {&kSaveRead, &kSaveWrite};
        if (s_mode != Mode::None)
        {
            for (const Site* s : {&kGetSubBag, &kOrganizePartner, &kOrganizePartnerBag, &kOrganizeEnd1, &kOrganizeEnd2,
                                  &kScrollUp, &kScrollDown, &kScrollLeft, &kScrollRight, &kScrollRightTwo,
                                  &kTypewriterPhase, &kMenuOpenAnimation, &kMenuStart, &kMenuChangeCharacter,
                                  &kMenuClose, &kExchangeFreeSlots, &kShaftCheck, &kNewGame, &kSaveSlot, &kLoadSlot})
                sites.push_back(s);
            if (s_listScreen)
            {
                sites.push_back(&kInventoryUnits);
                sites.push_back(&kListKeys);
            }
            if (s_mode == Mode::Typewriter)
            {
                for (const Site* s : {&kHasRibbon, &kNoRibbon, &kTypewriterChoice})
                    sites.push_back(s);
            }
            else
            {
                for (const Site* s : {&kBoxExamine, &kObstacleTableCmp, &kObstacleTableMov})
                    sites.push_back(s);
            }
            if (!s_allowLeave)
            {
                sites.push_back(&kLeaveSound);
                sites.push_back(&kLeaveState);
            }
        }
        bool sitesOk = true;
        for (const Site* s : sites)
            sitesOk &= CheckSite(*s);
        auto noBox = [] {
            if (s_mode == Mode::Typewriter)
                Log("itembox: error: the item box is not available: the typewriter still offers it (this mod's "
                    "messages), but choosing it does nothing");
            else if (s_mode == Mode::Box)
                Log("itembox: error: the item box is not available: examining a box in a typewriter room runs that "
                    "room's typewriter instead (%s)",
                    InstallBoxSavePointFallback() ? "save point fixed"
                                                  : "error: its save point could not be fixed; don't save from a box");
        };
        if (!sitesOk)
        {
            Log("itembox: error: game code differs from the Jan 28 2025 build (or another mod changed it); "
                "no item box or save hooks installed");
            noBox();
            return;
        }
        // Not required, and checked only once the box will be installed: without it, a click in the box
        // window still acts on the window under the list.
        if (s_mode != Mode::None && s_listScreen)
        {
            s_listMouse = CheckSite(kListMouse, true);
            if (!s_listMouse)
                Log("itembox: note: clicks in the box window are not turned off under the box list");
        }

        if (!s_arena.Init(0x2000))
        {
            Log("itembox: error: VirtualAlloc failed (%lu); nothing installed", GetLastError());
            noBox();
            return;
        }
        std::vector<Patch> patches;
        bool ok = true;
        BuildSavePatches(patches, ok);
        if (s_mode != Mode::None)
            BuildBoxPatches(patches, ok);
        if (!ok)
        {
            Log("itembox: error: trampoline space exhausted; nothing installed");
            noBox();
            return;
        }
        // All or nothing, like the site check: a read hook without its write hook would drop the box data
        // on the next save. On a failed write, the patches already written are put back.
        for (size_t i = 0; i < patches.size(); i++)
        {
            const Site& site = *patches[i].site;
            if (WriteMemory(reinterpret_cast<void*>(site.address), patches[i].bytes, site.length))
                continue;
            Log("itembox: error: could not patch 0x%08X (%s); undoing the %zu patches written, nothing installed",
                static_cast<unsigned>(site.address), site.name, i);
            for (size_t j = i; j-- > 0;)
            {
                const Site& done = *patches[j].site;
                if (!WriteMemory(reinterpret_cast<void*>(done.address), done.expect, done.length))
                    Log("itembox: error: could not restore 0x%08X (%s)", static_cast<unsigned>(done.address), done.name);
            }
            noBox();
            return;
        }
        s_installed = true;
        Log("itembox: installed %zu patches (%s)", patches.size(),
            s_mode != Mode::None ? "item box and save data" : "save data pass-through only");
    }

    bool ItemBoxEnabled()
    {
        return s_installed && s_mode != Mode::None;
    }

    bool ItemBoxDebugOpen(const char** reason)
    {
        *reason = "";
        if (!ItemBoxEnabled())
        {
            *reason = "the item box is off (see enhanced.log)";
            return false;
        }
        void* roomControl = *reinterpret_cast<void**>(kRoomControl);
        void* inventory = *reinterpret_cast<void**>(kInventoryManager);
        if (roomControl == nullptr || inventory == nullptr)
        {
            *reason = "no room or inventory yet";
            return false;
        }
        if (s_open)
        {
            *reason = "the item box is already open";
            return false;
        }
        // Only from the room's main phase with no change pending. Second PC acceptance (16 Dec 2026): CoopTest 46's
        // open came with the host's grant while the last box was still closing (its inventory phase on the stack,
        // seconds at ~5 fps; s_open is cleared at the close's start); each pushed one more inventory phase
        // ([1,5,5,5,5]) and the game stayed in a sub-screen, its co-op inboxes filling.
        auto rc = game::room::sRoomControl::m_instance;
        if (rc == nullptr || rc->mPhases.mPhase != kMainPhase || !CanRequestWarp())
        {
            *reason = "the room is not in its main phase (a menu, a door or an event)";
            return false;
        }
        // What the typewriter's Yes does (Hook_TypewriterOpenBox), then its request for the inventory phase.
        reinterpret_cast<bool(__thiscall*)(void*)>(kSubPictReadyButton)(inventory);
        {
            Lock lock;
            s_box.Open();
            s_atOpen = s_box.Contents();
            s_open = 1;
            LogBox("opened (debug)");
        }
        reinterpret_cast<void(__thiscall*)(void*, int)>(kPushPhase)(roomControl, kInventoryPhase);
        return true;
    }

    void ItemBoxDebugFill(const std::vector<std::pair<int, int>>& items)
    {
        if (!ItemBoxEnabled())
        {
            Log("debug: box_items ignored (item box off)");
            return;
        }
        std::vector<ib::Item> contents;
        for (const auto& [id, count] : items)
        {
            contents.push_back(ib::Item{id, count});
            if (ib::IsTwoSlot(id))
                contents.push_back(ib::Item{ib::kFiller, 0});
        }
        Lock lock;
        s_open = 0;
        s_box.SetContents(contents);
        s_generation++;
        LogBox("filled from enhanced-debug.ini");
    }

    bool ItemBoxDebugMove(int arg, const char** reason)
    {
        *reason = "";
        if (!ItemBoxEnabled() || !s_open)
        {
            *reason = "the item box is not open";
            return false;
        }
        constexpr size_t kPlayerControlled = 0x2C; // sPlayer::mpControlled
        auto player = *reinterpret_cast<uint8_t**>(kPlayerManager);
        void* controlled = player != nullptr ? *reinterpret_cast<void**>(player + kPlayerControlled) : nullptr;
        auto bag = controlled != nullptr ? reinterpret_cast<ib::Bag*(__thiscall*)(void*)>(kGetBag)(controlled) : nullptr;
        if (bag == nullptr)
        {
            *reason = "no bag";
            return false;
        }
        Lock lock;
        ib::Bag& view = s_box.View();
        bool deposit = arg < 0x100;
        int from = arg & 0xFF;
        ib::Item* src = from < ib::kViewSlots ? &(deposit ? bag->items : view.items)[from] : nullptr;
        ib::Item* dst = nullptr;
        for (ib::Item& slot : deposit ? view.items : bag->items)
            if (slot.Empty())
            {
                dst = &slot;
                break;
            }
        if (src == nullptr || src->Empty() || src->IsFiller() || ib::IsTwoSlot(src->id))
        {
            *reason = "no one-slot item there";
            return false;
        }
        if (dst == nullptr)
        {
            *reason = "no empty slot";
            return false;
        }
        *dst = *src;
        *src = ib::Item{};
        // Keep the source tidy (items first): the items after it move up a slot.
        ib::Item* items = deposit ? bag->items : view.items;
        for (int i = from; i + 1 < ib::kViewSlots; i++)
            items[i] = items[i + 1];
        items[ib::kViewSlots - 1] = ib::Item{};
        s_box.SyncFromView();
        if (s_menu != nullptr)
            DrawBags(s_menu);
        enhanced::Log("itembox: debug: %s item %d x%d", deposit ? "put into the box:" : "taken from the box:", dst->id, dst->count);
        return true;
    }

    void ItemBoxSetCloseListener(void (*listener)(const ItemBoxItems& atOpen, const ItemBoxItems& atClose))
    {
        s_closeListener = listener;
    }

    void ItemBoxKeepSlotRecords(bool keep)
    {
        s_keepSlotRecords = keep;
    }

    bool ItemBoxIsOpen()
    {
        return s_open != 0;
    }

    bool ItemBoxLiveContents(ItemBoxItems& out)
    {
        Lock lock;
        std::vector<ib::Item> items;
        if (!s_open || !s_box.LiveContents(items))
            return false;
        out = ToPairs(items);
        return true;
    }

    void ItemBoxSetChoiceListener(bool (*listener)(bool box))
    {
        s_choiceListener = listener;
    }

    bool SaveFileReadHere()
    {
        return s_mirrorRead.load();
    }

    int ItemBoxMode()
    {
        if (!ItemBoxEnabled())
            return 0;
        return s_mode == Mode::Typewriter ? 1 : s_mode == Mode::Box ? 2 : 0;
    }

    uint32_t ItemBoxContents(ItemBoxItems& out)
    {
        Lock lock;
        out = ToPairs(s_open ? s_atOpen : s_box.Contents());
        return s_generation;
    }

    bool ItemBoxReplace(const ItemBoxItems& items)
    {
        if (!ItemBoxEnabled())
            return false;
        std::vector<ib::Item> contents;
        for (const auto& [id, count] : items)
            contents.push_back(ib::Item{id, count});
        Lock lock;
        if (s_open)
            return false;
        s_box.SetContents(contents); // its layout puts the fillers back
        LogBox("replaced (co-op)");
        return true;
    }
}
