// Item box (biorand/re0#129, #132): a box shared by both characters, opened from any typewriter or
// from item boxes placed in the typewriter rooms.
//
// Seed options, from seed.ini at the root of a mod (the last mod that has one):
//   item_box=none|typewriter|box   (default none)
//   allow_leave=0|1                (default 0: the inventory's Leave option is off while there is a box)
//   box=<room>,<minX>,<minZ>,<maxX>,<maxZ>,<minY>,<maxY>   (item_box=box, one per room: the box's
//                                  footprint in world coordinates; characters are kept out of it)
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
//    box goes straight to the inventory phase; typewriters are vanilla. Each frame, Rebecca and Billy
//    are pushed out of the boxes' footprints (the obstacle model has no collision).
//  * Box screen. While the box is open, the partner's bag the inventory shows is the box's six-slot
//    view (ItemBox, itembox_logic.h). The cursor handlers of the partner's bag scroll the view when
//    the cursor moves past its first or last row.
//  * Save data. data0.bin is read and written through ISteamRemoteStorage. After the vanilla data we
//    keep re0box's IBOX block, one box per save slot. The slot save copies the live box into its slot,
//    the slot load restores it. With item_box=none, whatever follows the vanilla data is written
//    back unchanged.

#include "guard.h"
#include "hook.h"
#include "itembox_logic.h"
#include "loader.h"
#include "log.h"
#include "x86emit.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <vector>

namespace
{
    namespace ib = biorand::itembox;
    using biorand::x86::Emitter;
    using namespace biorand::x86;

    // --- Game addresses (Jan 28 2025) --------------------------------------------------------------

    // Functions we call.
    constexpr uintptr_t kPlayerManager = 0xDCBF3C;      // sPlayer*; partner character at +0x3C (0x96CD30)
    constexpr size_t kPlayerPartner = 0x3C;
    constexpr uintptr_t kGetCharacterBag = 0x50DC70;    // Bag* __thiscall(character*)
    constexpr uintptr_t kDrawBags = 0x5E7240;           // void __thiscall(menu*): redraws both bags
    constexpr uintptr_t kPlaySound = 0x5EECC0;          // int __cdecl(int id)
    constexpr uintptr_t kPrepareInventory = 0x5D7550;   // bool __thiscall(*(0xDCEBD0))
    constexpr uintptr_t kInventoryManager = 0xDCEBD0;
    constexpr uintptr_t kRequestPhase = 0x610E00;       // void __thiscall(sRoomControl*, phase), ret 4
    constexpr uintptr_t kCountFreeSlots = 0x4DB480;     // int __thiscall(Bag*)
    constexpr uintptr_t kPlayMenuAnimation = 0x5DC170;  // void __thiscall(menu*, int), ret 4
    constexpr uintptr_t kNewGameInit = 0x4112B0;        // called once when a new game starts
    constexpr uintptr_t kMemoryStreamInit = 0x6FA100;   // __thiscall(stream*, buf, size, flags), ret 0xC
    constexpr uintptr_t kShaftCheckCallee = 0x526490;

    // Inventory menu (cInventory, edi in its update).
    constexpr size_t kMenuExchange = 0x28B;          // i8: 0 = exchanging with the partner allowed
    constexpr size_t kMenuPartnerCursor = 0x2BC;     // i32: cursor in the partner's bag
    constexpr size_t kMenuPartnerShown = 0x2CA;      // u8: the partner's bag is on screen

    constexpr int kMoveSound = 0x802;
    constexpr uint32_t kFailSound = 0x805;
    constexpr int kInventoryPhase = 5;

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
    constexpr Site kSaveWrite = {"save write (ISteamRemoteStorage::FileWrite)", 0x8B3AA1, 7,
                                 {0x50, 0x8B, 0x07, 0x8B, 0xCB, 0xFF, 0xD0}};

    // Item box.
    constexpr Site kGetPartnerBag = {"get partner bag", 0x4DCA00, 6, {0x83, 0xEC, 0x08, 0x56, 0x8B, 0xF1}};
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
    constexpr Site kMenuOpenAnimation = {"inventory: open animation", 0x5E1EBF, 5, {0xE8, 0xAC, 0xA2, 0xFF, 0xFF}};
    constexpr Site kMenuStart = {"inventory: start", 0x5E1EF6, 6, {0xFF, 0x87, 0x94, 0x02, 0x00, 0x00}};
    constexpr Site kMenuChangeCharacter = {"inventory: change character", 0x5E2F3A, 7,
                                           {0x80, 0xBF, 0xCA, 0x02, 0x00, 0x00, 0x01}};
    constexpr Site kMenuClose = {"inventory: close", 0x5D8D03, 5, {0x8B, 0x46, 0x60, 0x6A, 0x00}};
    constexpr Site kExchangeFreeSlots = {"exchange: partner free slots", 0x5E4204, 5, {0xE8, 0x77, 0x72, 0xEF, 0xFF}};
    constexpr Site kShaftCheck = {"exchange: shaft key check", 0x5E40E3, 5, {0xE8, 0xA8, 0x23, 0xF4, 0xFF}};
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

    // Box collision: called once a frame (sGameTool::move, as the bot's late frame hook).
    constexpr uintptr_t kGameToolMoveSlot = 0xCB4CB4 + 0x24;
    constexpr size_t kPlayerControlled = 0x2C;
    constexpr size_t kUnitPos = 0x40;      // float[3], world
    constexpr size_t kUnitScene = 0xFF4;   // cScene*
    constexpr size_t kSceneBaseRoom = 0x08;
    constexpr size_t kSceneRoom = 0x0C;
    constexpr float kBoxKeepOut = 22.0f;   // how close a character's centre may come to a box
    constexpr uint8_t kBoxSavePointFlag = 0x80;

    // --- State ---------------------------------------------------------------------------------------

    enum class Mode
    {
        None,
        Typewriter,
        Box,
    };

    const char* ModeName(Mode mode)
    {
        return mode == Mode::Typewriter ? "typewriter" : mode == Mode::Box ? "box" : "none";
    }

    struct BoxArea
    {
        int room;
        float minX, minZ, maxX, maxZ, minY, maxY;
    };
    constexpr int kMaxBoxAreas = 64;
    BoxArea s_boxAreas[kMaxBoxAreas];
    int s_boxAreaCount;

    using VoidThisFn = void(__thiscall*)(void*);
    VoidThisFn s_realGameToolMove;

    enum class TailMode
    {
        Passthrough, // write back what followed the vanilla data, unchanged
        Boxes,       // write an IBOX block from s_saves
    };

    Mode s_mode = Mode::None;
    bool s_allowLeave = false;
    bool s_installed = false;

    CRITICAL_SECTION s_lock;
    ib::ItemBox s_box;
    ib::SaveBoxes s_saves;
    TailMode s_tailMode = TailMode::Passthrough;

    // Read by trampolines.
    volatile uint8_t s_open;
    volatile uint8_t s_hadRibbon;

    bool s_openRequested;
    void* s_boxOwner; // the partner when the box was opened
    int8_t s_savedExchange;

    void* s_realGetPartnerBag; // trampoline to the original function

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

    void DrawBags(void* menu)
    {
        reinterpret_cast<void(__thiscall*)(void*)>(kDrawBags)(menu);
    }

    void PlaySound(int id)
    {
        reinterpret_cast<int(__cdecl*)(int)>(kPlaySound)(id);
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
        biorand::Log("itembox: %s (%zu slots) [%s]", what, items.size(), text);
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
        return partner != nullptr ? reinterpret_cast<void*(__thiscall*)(void*)>(kGetCharacterBag)(partner) : nullptr;
    }

    // After the game organized a bag: if it was the box view, take the change into the box.
    void __cdecl Hook_AfterOrganize()
    {
        if (!s_open)
            return;
        Lock lock;
        s_box.SyncFromView();
    }

    void __cdecl Hook_ScrollUp(void* menu)
    {
        if (!s_open)
            return;
        Lock lock;
        if (!s_box.Scroll(-1))
            return;
        DrawBags(menu);
        int& cursor = At<int>(menu, kMenuPartnerCursor);
        if (cursor > 0 && cursor < ib::kViewSlots && s_box.View().items[cursor].IsFiller())
            cursor--;
        // The "no move" exit doesn't play the cursor sound.
        PlaySound(kMoveSound);
    }

    int __cdecl Hook_ScrollDown(void* menu, int index)
    {
        if (!s_open)
            return index;
        Lock lock;
        if (index >= ib::kViewSlots && s_box.Scroll(1))
        {
            DrawBags(menu);
            index -= 2;
        }
        if (index > 0 && index < ib::kViewSlots && s_box.View().items[index].IsFiller())
            index--;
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

    // The typewriter showed its message. Returns nonzero if the game should go on (save or box).
    int __cdecl Hook_TypewriterChoice(int choice)
    {
        bool ribbon = s_hadRibbon != 0;
        // With a ribbon: 1 Yes (save), 2 No, 3 Use (box). Without: 1 Yes (box), 2 No.
        s_openRequested = ribbon ? choice == 3 : choice == 1;
        bool proceed = ribbon ? choice == 1 || choice == 3 : choice == 1;
        biorand::Log("itembox: typewriter choice %d (%s ink ribbon): %s", choice, ribbon ? "with" : "without",
                     s_openRequested ? "open the box" : proceed ? "save" : "cancel");
        return proceed ? 1 : 0;
    }

    // The typewriter is about to ask for the save phase. Returns nonzero to ask for the inventory instead.
    int __cdecl Hook_TypewriterOpenBox()
    {
        if (!s_openRequested)
            return 0;
        s_openRequested = false;
        reinterpret_cast<bool(__thiscall*)(void*)>(kPrepareInventory)(*reinterpret_cast<void**>(kInventoryManager));
        Lock lock;
        s_box.Open();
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
        biorand::Log("itembox: box examined (save point %d)", savePoint & ~kBoxSavePointFlag);
        return 1;
    }

    // Box: where each character was last seen outside every box (index 0 controlled, 1 partner).
    struct LastPosition
    {
        void* unit;
        int room;
        float x, z;
    };
    LastPosition s_lastOutside[2];

    // The box of `room` that (x, z) at height y is in, with kBoxKeepOut around it, or null.
    const BoxArea* BoxAt(int room, int baseRoom, float x, float y, float z)
    {
        for (int i = 0; i < s_boxAreaCount; i++)
        {
            const BoxArea& a = s_boxAreas[i];
            if ((a.room == room || a.room == baseRoom) && y >= a.minY && y <= a.maxY && x > a.minX - kBoxKeepOut &&
                x < a.maxX + kBoxKeepOut && z > a.minZ - kBoxKeepOut && z < a.maxZ + kBoxKeepOut)
                return &a;
        }
        return nullptr;
    }

    // Box: keeps a character out of the boxes of its room. A move into a box is undone on the axis that
    // went in (so the character slides along it), or on both; only a character that was never seen
    // outside (teleported, spawned) is pushed out by the nearest side.
    void KeepOutOfBoxes(uint8_t* unit, LastPosition& last)
    {
        auto scene = *reinterpret_cast<uint8_t**>(unit + kUnitScene);
        if (scene == nullptr)
            return;
        int room = *reinterpret_cast<int32_t*>(scene + kSceneRoom);
        int baseRoom = *reinterpret_cast<int32_t*>(scene + kSceneBaseRoom);
        auto pos = reinterpret_cast<float*>(unit + kUnitPos);
        const BoxArea* box = BoxAt(room, baseRoom, pos[0], pos[1], pos[2]);
        if (box == nullptr)
        {
            last = {unit, room, pos[0], pos[2]};
            return;
        }
        if (last.unit == unit && last.room == room)
        {
            if (BoxAt(room, baseRoom, pos[0], pos[1], last.z) == nullptr)
                pos[2] = last.z;
            else if (BoxAt(room, baseRoom, last.x, pos[1], pos[2]) == nullptr)
                pos[0] = last.x;
            else
            {
                pos[0] = last.x;
                pos[2] = last.z;
            }
            return;
        }
        float x0 = box->minX - kBoxKeepOut, x1 = box->maxX + kBoxKeepOut;
        float z0 = box->minZ - kBoxKeepOut, z1 = box->maxZ + kBoxKeepOut;
        float left = pos[0] - x0, right = x1 - pos[0], front = pos[2] - z0, back = z1 - pos[2];
        float m = left;
        if (right < m) m = right;
        if (front < m) m = front;
        if (back < m) m = back;
        if (m == left) pos[0] = x0;
        else if (m == right) pos[0] = x1;
        else if (m == front) pos[2] = z0;
        else pos[2] = z1;
    }

    void __fastcall Hook_GameToolMove(void* self, void* /*edx*/)
    {
        if (s_realGameToolMove != nullptr)
            s_realGameToolMove(self);
        biorand::Guarded([] {
            auto player = *reinterpret_cast<uint8_t**>(kPlayerManager);
            if (player == nullptr)
                return;
            const size_t offsets[] = {kPlayerControlled, kPlayerPartner};
            for (int i = 0; i < 2; i++)
            {
                auto unit = *reinterpret_cast<uint8_t**>(player + offsets[i]);
                if (unit != nullptr)
                    KeepOutOfBoxes(unit, s_lastOutside[i]);
            }
        });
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
    }

    void __cdecl Hook_ChangeCharacter(void* menu)
    {
        if (!s_open)
            return;
        At<int8_t>(menu, kMenuExchange) = PartnerCharacter() == s_boxOwner ? 0 : s_savedExchange;
    }

    void __cdecl Hook_MenuClose()
    {
        if (!s_open)
            return;
        Lock lock;
        s_open = 0;
        s_box.Close();
        LogBox("closed");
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
                biorand::Log("itembox: made room for a two-slot item (view at slot %d, cursor %d)", s_box.Top(), cursor);
                DrawBags(menu);
            }
        }
        return reinterpret_cast<int(__thiscall*)(void*)>(kCountFreeSlots)(bag);
    }

    void __cdecl Hook_NewGame()
    {
        Lock lock;
        s_open = 0;
        s_box.SetContents({});
        biorand::Log("itembox: new game, box emptied");
    }

    void __cdecl Hook_SaveSlot(int slot)
    {
        if (slot < 0 || slot >= ib::kSaveSlots)
            return;
        Lock lock;
        s_saves.slots[static_cast<size_t>(slot)] = s_box.Contents();
        if (s_tailMode != TailMode::Boxes)
            biorand::Log("itembox: save slot %d; the box is NOT written: data0.bin has data we can't read", slot);
        char what[48];
        std::snprintf(what, sizeof(what), "saved to slot %d", slot);
        LogBox(what);
    }

    void __cdecl Hook_LoadSlot(int slot)
    {
        if (slot < 0 || slot >= ib::kSaveSlots)
            return;
        Lock lock;
        s_open = 0;
        s_box.SetContents(s_saves.slots[static_cast<size_t>(slot)]);
        char what[48];
        std::snprintf(what, sizeof(what), "loaded from slot %d", slot);
        LogBox(what);
    }

    // data0.bin was read into buf. Returns the size the game should see: the vanilla data only.
    uint32_t __cdecl Hook_SaveRead(const uint8_t* buf, uint32_t size)
    {
        if (buf == nullptr || size <= ib::kVanillaSaveSize)
        {
            Lock lock;
            s_saves.Clear();
            s_tailMode = s_mode != Mode::None ? TailMode::Boxes : TailMode::Passthrough;
            biorand::Log("itembox: read save data (%u bytes, no box data)", size);
            return size;
        }
        Lock lock;
        const uint8_t* tail = buf + ib::kVanillaSaveSize;
        size_t tailSize = size - ib::kVanillaSaveSize;
        if (s_mode == Mode::None)
        {
            s_saves.Clear();
            s_saves.trailing.assign(tail, tail + tailSize);
            s_tailMode = TailMode::Passthrough;
            biorand::Log("itembox: read save data; %zu bytes after the vanilla data kept as they are (item box off)",
                         tailSize);
            return static_cast<uint32_t>(ib::kVanillaSaveSize);
        }
        switch (ib::ParseTail(tail, tailSize, s_saves))
        {
        case ib::ParseResult::Ok:
        {
            s_tailMode = TailMode::Boxes;
            int used = 0;
            for (const auto& slot : s_saves.slots)
                used += slot.empty() ? 0 : 1;
            biorand::Log("itembox: read save data; IBOX block with %d non-empty boxes, %zu bytes after it",
                         used, s_saves.trailing.size());
            break;
        }
        case ib::ParseResult::Invalid:
            // Never destroy data we don't understand: keep it, and don't save boxes this session.
            s_tailMode = TailMode::Passthrough;
            biorand::Log("itembox: error: %zu bytes after the vanilla save data are not an IBOX block; "
                         "they are kept, and boxes are not saved this session", tailSize);
            break;
        case ib::ParseResult::NoBoxData:
            s_tailMode = TailMode::Boxes;
            break;
        }
        return static_cast<uint32_t>(ib::kVanillaSaveSize);
    }

    using FileWriteFn = bool(__thiscall*)(void* self, const char* name, const void* data, int32_t size);

    // Replaces the game's ISteamRemoteStorage::FileWrite call for data0.bin.
    bool __stdcall Hook_SaveWrite(void* storage, const char* name, const void* data, int32_t size)
    {
        auto fileWrite = (*reinterpret_cast<FileWriteFn**>(storage))[0];
        if (data == nullptr || size != static_cast<int32_t>(ib::kVanillaSaveSize))
            return fileWrite(storage, name, data, size);

        std::vector<uint8_t> tail;
        {
            Lock lock;
            tail = s_tailMode == TailMode::Boxes ? ib::WriteTail(s_saves) : s_saves.trailing;
        }
        if (tail.empty())
            return fileWrite(storage, name, data, size);

        std::vector<uint8_t> file(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        file.insert(file.end(), tail.begin(), tail.end());
        bool ok = fileWrite(storage, name, file.data(), static_cast<int32_t>(file.size()));
        biorand::Log("itembox: wrote %s: %d + %zu bytes (%s)%s", name != nullptr ? name : "?", size, tail.size(),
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

    bool CheckSite(const Site& site)
    {
        if (std::memcmp(reinterpret_cast<const void*>(site.address), site.expect, site.length) == 0)
            return true;
        char found[3 * 11 + 1] = {};
        auto p = reinterpret_cast<const uint8_t*>(site.address);
        for (int i = 0; i < site.length; i++)
            std::snprintf(found + i * 3, 4, "%02X ", p[i]);
        biorand::Log("itembox: error: unexpected code at 0x%08X (%s): %s", static_cast<unsigned>(site.address), site.name,
                     found);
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
        // stack. size = Hook_SaveRead(ebx, ebp); then the original stream setup with that size.
        uintptr_t t = Trampoline([](Emitter& e) {
            e.Push(Ebp);
            e.Push(Ebx);
            e.Call(Fn(&Hook_SaveRead));
            e.AddEsp(8);
            e.Push(Eax);
            e.Push(Ebx);
            e.LeaEcxEsp(0x34);
            e.Call(kMemoryStreamInit);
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
            e.Bytes(kGetPartnerBag.expect, kGetPartnerBag.length);
            e.Jmp(kGetPartnerBag.address + kGetPartnerBag.length);
        }));
        ok &= s_realGetPartnerBag != nullptr;
        patches.push_back(Branch(kGetPartnerBag, Fn(&Hook_GetPartnerBag), false));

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
        if (s_mode == Mode::Typewriter)
            add(kTypewriterChoice, t, true);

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
            e.Jmp(kRequestPhase);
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
            e.Jmp(kPlayMenuAnimation);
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
            e.Jmp(kShaftCheckCallee);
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
            e.Jmp(kNewGameInit);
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

    // seed.ini at the root of a mod: item_box=, allow_leave=.
    void LoadSettings()
    {
        wchar_t path[MAX_PATH * 2];
        const wchar_t* modName = nullptr;
        if (!biorand::FindModFile(L"seed.ini", path, &modName))
            return;
        biorand::LogW(L"itembox: seed.ini from %s", modName);
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return;
        char text[8192];
        DWORD read = 0;
        ReadFile(f, text, sizeof(text) - 1, &read, nullptr);
        CloseHandle(f);
        text[read] = '\0';

        char* next = nullptr;
        for (char* line = strtok_s(text, "\r\n", &next); line != nullptr; line = strtok_s(nullptr, "\r\n", &next))
        {
            while (*line == ' ' || *line == '\t')
                line++;
            if (*line == '\0' || *line == '#' || *line == ';' || *line == '[')
                continue;
            char* eq = std::strchr(line, '=');
            if (eq == nullptr)
                continue;
            *eq = '\0';
            char* key = line;
            char* value = eq + 1;
            for (char* end = eq; end > key && (end[-1] == ' ' || end[-1] == '\t'); end--)
                end[-1] = '\0';
            while (*value == ' ' || *value == '\t')
                value++;
            for (size_t n = std::strlen(value); n > 0 && (value[n - 1] == ' ' || value[n - 1] == '\t'); n--)
                value[n - 1] = '\0';

            if (_stricmp(key, "item_box") == 0)
            {
                if (_stricmp(value, "typewriter") == 0)
                    s_mode = Mode::Typewriter;
                else if (_stricmp(value, "box") == 0)
                    s_mode = Mode::Box;
                else if (_stricmp(value, "none") == 0)
                    s_mode = Mode::None;
                else
                    biorand::Log("itembox: unknown item_box '%s' (expected none, typewriter or box); none", value);
            }
            else if (_stricmp(key, "box") == 0)
            {
                // <room>,<minX>,<minZ>,<maxX>,<maxZ>,<minY>,<maxY>
                double v[7];
                int n = 0;
                const char* p = value;
                for (; n < 7; n++)
                {
                    char* end = nullptr;
                    v[n] = std::strtod(p, &end);
                    if (end == p || (n < 6 ? *end != ',' : *end != '\0'))
                        break;
                    p = end + 1;
                }
                if (n == 7 && s_boxAreaCount < kMaxBoxAreas)
                {
                    s_boxAreas[s_boxAreaCount++] = {static_cast<int>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2]),
                                                    static_cast<float>(v[3]), static_cast<float>(v[4]),
                                                    static_cast<float>(v[5]), static_cast<float>(v[6])};
                }
                else
                    biorand::Log("itembox: ignored box=%s", value);
            }
            else if (_stricmp(key, "allow_leave") == 0)
            {
                s_allowLeave = std::strcmp(value, "0") != 0;
            }
        }
    }

    // re0box hooks the same code. If it runs, leave everything to it.
    bool Re0BoxRunning()
    {
        wchar_t path[MAX_PATH * 2];
        bool file = biorand::FormatPath(path, L"%s\\scripts\\re0box.asi", biorand::GameDir()) &&
                    GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
        bool loaded = GetModuleHandleW(L"re0box.asi") != nullptr || GetModuleHandleW(L"re0box.dll") != nullptr;
        if (loaded)
        {
            biorand::Log("itembox: re0box is loaded; it provides the item box and its save data, so BioRand "
                         "installs no item box or save hooks");
            return true;
        }
        if (file)
            biorand::Log("itembox: found scripts\\re0box.asi, but it is not loaded (BioRand's dinput8.dll replaces "
                         "the ASI loader it needs); BioRand provides the item box");
        return false;
    }
}

namespace biorand
{
    void InstallItemBox()
    {
        InitializeCriticalSection(&s_lock);
        LoadSettings();
        Log("itembox: item_box=%s allow_leave=%d boxes=%d", ModeName(s_mode), s_allowLeave ? 1 : 0, s_boxAreaCount);
        s_tailMode = s_mode != Mode::None ? TailMode::Boxes : TailMode::Passthrough;

        if (Re0BoxRunning())
            return;

        std::vector<const Site*> sites = {&kSaveRead, &kSaveWrite};
        if (s_mode != Mode::None)
        {
            for (const Site* s : {&kGetPartnerBag, &kOrganizePartner, &kOrganizePartnerBag, &kOrganizeEnd1, &kOrganizeEnd2,
                                  &kScrollUp, &kScrollDown, &kScrollLeft, &kScrollRight, &kScrollRightTwo,
                                  &kTypewriterPhase, &kMenuOpenAnimation, &kMenuStart, &kMenuChangeCharacter,
                                  &kMenuClose, &kExchangeFreeSlots, &kShaftCheck, &kNewGame, &kSaveSlot, &kLoadSlot})
                sites.push_back(s);
            if (s_mode == Mode::Typewriter)
            {
                for (const Site* s : {&kHasRibbon, &kNoRibbon, &kTypewriterChoice})
                    sites.push_back(s);
            }
            else
            {
                sites.push_back(&kBoxExamine);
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
        if (!sitesOk)
        {
            Log("itembox: error: game code differs from the Jan 28 2025 build (or another mod changed it); "
                "no item box or save hooks installed");
            return;
        }

        if (!s_arena.Init(0x2000))
        {
            Log("itembox: error: VirtualAlloc failed (%lu); nothing installed", GetLastError());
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
            return;
        }
        for (const Patch& p : patches)
        {
            if (!WriteMemory(reinterpret_cast<void*>(p.site->address), p.bytes, p.site->length))
                Log("itembox: error: could not patch 0x%08X (%s)", static_cast<unsigned>(p.site->address), p.site->name);
        }
        s_installed = true;
        Log("itembox: installed %zu patches (%s)", patches.size(),
            s_mode != Mode::None ? "item box and save data" : "save data pass-through only");

        if (s_mode == Mode::Box && s_boxAreaCount != 0)
        {
            auto slot = reinterpret_cast<void**>(kGameToolMoveSlot);
            s_realGameToolMove = reinterpret_cast<VoidThisFn>(*slot);
            void* hook = reinterpret_cast<void*>(&Hook_GameToolMove);
            Log("itembox: box collision (sGameTool::move): %s", WriteMemory(slot, &hook, sizeof(hook)) ? "ok" : "failed");
        }
    }

    bool ItemBoxEnabled()
    {
        return s_installed && s_mode != Mode::None;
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
        LogBox("filled from biorand-debug.ini");
    }
}
