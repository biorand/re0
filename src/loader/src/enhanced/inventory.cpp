// Larger inventory (prototype): 8 or 10 slots per character instead of 6, from Options > Enhanced >
// Inventory size (applied when the game starts). See inventory_logic.h for the slot indices and the
// save block, and the Inventory Size wiki page.
//
// Memory. Each character's bag is a 0x40-byte struct inside sItem (*0xDCBF44): Rebecca's at +0x20,
// Billy's at +0x60, packed, so they can't grow where they are. sItem is made bigger instead (its
// allocation at 0x59D842, 0xA4 bytes) and two 0x74-byte bags follow the vanilla fields: Rebecca's at
// +0xA4, Billy's at +0x118. Every getter of a character's bag (0x4DC8B0 by character, 0x4DC8E0 the
// player's, 0x4DCA00 the partner's) returns the new bags. The vanilla bags stay where they are and
// are only used where the game copies whole bags in and out of sItem: the new game setup (0x4DDA30),
// the slot load (0x4DDCE0) and the slot save (0x4DDDD0). After the first two, they are copied into the
// new bags; before the save, the new bags are copied into them.
//
// Code. The game's bag code addresses slots by index (bag + 4 + index * 8), with tsl::array bounds
// checks against 6. Code that works on one slot needs only the bounds checks raised (they are
// asserts that crash). The functions that loop over the slots are replaced by ours, which loop over
// the slot indices of inventory_logic.h; for a vanilla-sized bag (the item box's view, the vanilla
// bags) the game's own code runs, through a trampoline.
//
// Screen. The inventory screen still works on a six-slot bag window, which scrolls by a row (see "The
// inventory screen's views" below), but the window shows every row at once (see "The bag window's
// grid"): the Equipped box makes way for them, and an "E" (debugdraw.cpp's overlay) marks the equipped
// slot.

#include "inventory.h"

#include "debugdraw.h"
#include "guard.h"
#include "hook.h"
#include "inventory_logic.h"
#include "loader.h"
#include "log.h"
#include "mt/cGUIInstance.h"
#include "mt/uGUI.h"
#include "x86emit.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace
{
    namespace inv = enhanced::inventory;
    using enhanced::x86::Emitter;
    using namespace enhanced::x86;
    using inv::Item;

    // --- Game addresses (Jan 28 2025) --------------------------------------------------------------

    constexpr uintptr_t kItemManager = 0xDCBF44; // sItem*
    constexpr uintptr_t kPlayerManager = 0xDCBF3C; // sPlayer*
    constexpr size_t kVanillaItemSize = 0xA4;
    constexpr size_t kOldBags[2] = {0x20, 0x60};
    constexpr size_t kNewBags[2] = {kVanillaItemSize, kVanillaItemSize + inv::kBagSize};
    constexpr size_t kItemSize = kVanillaItemSize + 2 * inv::kBagSize;

    // sItem helpers (__thiscall on sItem).
    constexpr uintptr_t kSlotSize = 0x4DC820;      // int (id): 2 for two-slot items, ret 4
    constexpr uintptr_t kMaxCount = 0x4DC880;      // int (id), ret 4
    constexpr uintptr_t kEquipWeapon = 0x4DD580;   // int (charId, id): weapon, -1 if not equippable, ret 8
    constexpr uintptr_t kStackType = 0x4DD470;     // int (id): -1 if it doesn't stack, ret 4
    constexpr uintptr_t kStackClass = 0x4DD3D0;    // int (id of the slot's item), ret 4
    constexpr uintptr_t kAmmoTable = 0xCC6918;     // i32[id]: ammo id - 0x1F for a weapon, 0 if none
    constexpr uintptr_t kStackTable = 0xCC69E0;    // i32[type * 15 + class]: stack capacity
    constexpr uintptr_t kPlayerUnit = 0x4EC780;    // unit* __thiscall(sPlayer)
    constexpr uintptr_t kPartnerUnit = 0x96CD30;   // unit* __thiscall(sPlayer)
    constexpr uintptr_t kUnitCharId = 0x522AF0;    // int __thiscall(unit)
    constexpr size_t kUnitHp = 0x1030;
    constexpr uintptr_t kItemLoad = 0x4DDCE0;      // void __thiscall(sItem, const SaveItems*), ret 4
    constexpr uintptr_t kItemSave = 0x4DDDD0;      // void __thiscall(sItem, SaveItems*), ret 4
    constexpr size_t kSaveSlotSize = 0x1C850;

    struct Site
    {
        const char* name;
        uintptr_t address;
        uint8_t length;
        uint8_t expect[11];
    };

    // The inventory screen.
    constexpr uintptr_t kRoomControl = 0xDCBEB4;    // sRoomControl*
    constexpr size_t kRoomPhase = 0xCC;             // current room phase
    constexpr int kInventoryPhase = 5;              // the sub screen: inventory, item get
    constexpr uintptr_t kDrawBags = 0x5E7240;       // void __thiscall(menu): redraws both bags
    constexpr uintptr_t kPlaySound = 0x5EECC0;      // int __cdecl(int id)
    constexpr int kMoveSound = 0x802;
    constexpr size_t kMenuCursor = 0x2B4;           // i32: the bag window's cursor (a slot of the view)
    constexpr size_t kMenuCursorHalf = 0x2C4;       // u8: on the second half of a two-slot item
    constexpr uintptr_t kCursorNoMove = 0x5E510E;   // the cursor handlers' "nothing to do" exit
    constexpr uintptr_t kCursorUpMove = 0x5E2003;   // up: the move (ecx = cursor - 2)
    constexpr uintptr_t kCursorUpTabs = 0x5E207D;   // up from the top row: into the tabs

    // sItem's allocation: push 0xA4.
    constexpr Site kAllocSize = {"sItem size", 0x59D842, 5, {0x68, 0xA4, 0x00, 0x00, 0x00}};
    // The bag getters' returns.
    constexpr Site kGetBagBilly = {"get bag: Billy", 0x4DC8D2, 6, {0x8D, 0x41, 0x60, 0xC2, 0x04, 0x00}};
    constexpr Site kGetBagRebecca = {"get bag: Rebecca", 0x4DC8D8, 6, {0x8D, 0x41, 0x20, 0xC2, 0x04, 0x00}};
    constexpr Site kPlayerBagBilly = {"player bag: Billy", 0x4DC937, 8, {0x8D, 0x46, 0x60, 0x5E, 0x83, 0xC4, 0x08, 0xC3}};
    constexpr Site kPlayerBagRebecca = {"player bag: Rebecca", 0x4DC93F, 8, {0x8D, 0x46, 0x20, 0x5E, 0x83, 0xC4, 0x08, 0xC3}};
    constexpr Site kPartnerBagBilly = {"partner bag: Billy", 0x4DCA54, 8, {0x8D, 0x46, 0x60, 0x5E, 0x83, 0xC4, 0x08, 0xC3}};
    constexpr Site kPartnerBagRebecca = {"partner bag: Rebecca", 0x4DCA5C, 8, {0x8D, 0x46, 0x20, 0x5E, 0x83, 0xC4, 0x08, 0xC3}};
    // Functions replaced (their first whole instructions, replayed by the trampoline to the original).
    constexpr Site kOrganize = {"organize", 0x4DA9D0, 8, {0x83, 0xEC, 0x3C, 0x53, 0x8B, 0x5C, 0x24, 0x44}};
    constexpr Site kHasAmmo = {"has ammo", 0x4DB1D0, 6, {0x51, 0x53, 0x56, 0x57, 0x8B, 0xF9}};
    constexpr Site kFindEmpty = {"find empty", 0x4DB440, 7, {0x56, 0x33, 0xF6, 0x57, 0x8D, 0x79, 0x04}};
    constexpr Site kCountFree = {"count free", 0x4DB480, 6, {0x53, 0x56, 0x33, 0xF6, 0x33, 0xDB}};
    constexpr Site kReload = {"reload", 0x4DB6B0, 6, {0x83, 0xEC, 0x2C, 0x53, 0x8B, 0xD9}};
    constexpr Site kCanStack = {"can stack", 0x4DBC70, 7, {0x83, 0xEC, 0x08, 0x55, 0x57, 0x8B, 0xF9}};
    constexpr Site kFindItem = {"find item", 0x4DBD60, 5, {0x53, 0x8B, 0x5C, 0x24, 0x08}};
    constexpr Site kStackAdd = {"stack add", 0x4DC070, 6, {0x83, 0xEC, 0x14, 0x57, 0x8B, 0xF9}};
    constexpr Site kRemapRead = {"organize remap read", 0x4DB680, 5, {0x56, 0x8B, 0x74, 0x24, 0x08}};
    constexpr Site kCountItem = {"count item (sItem)", 0x4DD6A0, 5, {0x83, 0xEC, 0x08, 0x53, 0x56}};
    constexpr Site kCountItem2 = {"count item", 0x5AF2C0, 6, {0x8B, 0x0D, 0x44, 0xBF, 0xDC, 0x00}};
    constexpr Site kResetItems = {"new game items", 0x4DDA30, 7, {0x83, 0xEC, 0x08, 0x53, 0x55, 0x56, 0x57}};
    // Add item: `cmp esi,6; jae fail` after the check for room. The extra slots are past 6.
    constexpr Site kAddRange = {"add item: slot range", 0x4DB5D9, 3, {0x83, 0xFE, 0x06}};
    // The bag window's cursor (the controlled character's bag, edi = menu): up, `mov ecx,[edi+0x2B4];
    // add ecx,-2; js tabs`, and down, `jge no-move` after `cursor + 2 < 6`.
    constexpr Site kCursorUp = {"bag cursor: up", 0x5E1FF8, 11,
                                {0x8B, 0x8F, 0xB4, 0x02, 0x00, 0x00, 0x83, 0xC1, 0xFE, 0x78, 0x7A}};
    constexpr Site kCursorDown = {"bag cursor: down", 0x5E20E2, 6, {0x0F, 0x8D, 0x26, 0x30, 0x00, 0x00}};
    // The slot load and save calls of sItem's part (call 0x4DDCE0 / call 0x4DDDD0).
    constexpr Site kLoadCall = {"slot load: items", 0x612861, 5, {0xE8, 0x7A, 0xB4, 0xEC, 0xFF}};
    constexpr Site kSaveCall = {"slot save: items", 0x6138D6, 5, {0xE8, 0xF5, 0xA4, 0xEC, 0xFF}};

    // The bag code (0x4DA800-0x4DE000): its tsl::array bounds checks (cmp x,6 before a call to the
    // assert, "...\tsl/array.h" at 0xCB57D0) are raised to kMaxIndex.
    constexpr uintptr_t kBagCodeStart = 0x4DA800;
    constexpr uintptr_t kBagCodeEnd = 0x4DE000;
    constexpr uintptr_t kAssert = 0x401F50;

    // --- State ---------------------------------------------------------------------------------------

    int s_slots = 6; // from the setting, when installed
    bool s_installed = false;
    bool s_sitesOk = false;
    int s_lastRemap[inv::kMaxIndex];
    inv::SaveData s_saves;
    CRITICAL_SECTION s_lock;

    struct Lock
    {
        Lock() { EnterCriticalSection(&s_lock); }
        ~Lock() { LeaveCriticalSection(&s_lock); }
    };

    uint8_t* ItemManager() { return *reinterpret_cast<uint8_t**>(kItemManager); }

    // The extended bags only; the vanilla ones and the item box's view keep 6 slots.
    bool IsExtended(const void* bag)
    {
        auto items = ItemManager();
        return s_installed && items != nullptr && (bag == items + kNewBags[0] || bag == items + kNewBags[1]);
    }

    int SlotCount(const void* bag) { return IsExtended(bag) ? s_slots : inv::kVanillaSlots; }

    Item* Items(void* bag) { return reinterpret_cast<Item*>(static_cast<uint8_t*>(bag) + inv::kItemsOffset); }
    int32_t& Equipped(void* bag) { return *reinterpret_cast<int32_t*>(static_cast<uint8_t*>(bag) + inv::kEquippedOffset); }
    int32_t CharId(void* bag) { return *static_cast<int32_t*>(bag); }

    template <typename R, typename... A>
    R ItemCall(uintptr_t fn, A... args)
    {
        return reinterpret_cast<R(__thiscall*)(void*, A...)>(fn)(ItemManager(), args...);
    }

    int SlotSize(int id) { return ItemCall<int>(kSlotSize, id); }
    int MaxCount(int id) { return ItemCall<int>(kMaxCount, id); }
    int EquipWeapon(int charId, int id) { return ItemCall<int>(kEquipWeapon, charId, id); }
    int StackType(int id) { return ItemCall<int>(kStackType, id); }
    int StackClass(int id) { return ItemCall<int>(kStackClass, id); }
    int32_t AmmoFor(int weapon)
    {
        int32_t ammo = reinterpret_cast<const int32_t*>(kAmmoTable)[weapon];
        return ammo == 0 ? 0 : ammo + 0x1F;
    }

    // Trampolines to the original functions.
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

        template <typename Build>
        uintptr_t Make(Build build)
        {
            Emitter e(base + used, size - used, reinterpret_cast<uintptr_t>(base + used));
            build(e);
            if (e.Overflowed())
                return 0;
            uintptr_t start = e.Start();
            used += (e.Size() + 15) & ~static_cast<size_t>(15);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(start), e.Size());
            return start;
        }
    } s_arena;

    uintptr_t OriginalOf(const Site& site)
    {
        return s_arena.Make([&](Emitter& e) {
            e.Bytes(site.expect, site.length);
            e.Jmp(site.address + site.length);
        });
    }

    uintptr_t s_origOrganize, s_origHasAmmo, s_origFindEmpty, s_origCountFree, s_origReload, s_origCanStack,
        s_origFindItem, s_origStackAdd, s_origResetItems;

    // --- Replacements ---------------------------------------------------------------------------------
    // __fastcall(this, edx, args...) is __thiscall for a callee that pops its arguments.

    int* OrganizeExtended(void* bag, int* remapOut)
    {
        inv::ItemRules rules{
            [](void*, int id) { return SlotSize(id); },
            [](void*, int id) { return MaxCount(id); },
            [](void*, int charId, int id) { return EquipWeapon(charId, id); },
            nullptr,
        };
        inv::Organize(Items(bag) , Equipped(bag), CharId(bag), s_slots, s_lastRemap, rules);
        // The caller's table has room for the vanilla six; 0x4DB680 reads the rest from ours.
        if (remapOut != nullptr)
            for (int i = 0; i < inv::kVanillaSlots; i++)
                remapOut[i] = s_lastRemap[i];
        return remapOut;
    }

    int* __fastcall Hook_Organize(void* bag, void*, int* remap)
    {
        if (!IsExtended(bag))
            return reinterpret_cast<int*(__thiscall*)(void*, int*)>(s_origOrganize)(bag, remap);
        return OrganizeExtended(bag, remap);
    }

    // Organize's remap table, read by add-item after it organized (0x4DB680): the caller's table has the
    // vanilla six entries; an extra slot's entry comes from the last organize of an extended bag.
    int __fastcall Hook_RemapRead(int* remap, void*, unsigned index)
    {
        if (index < static_cast<unsigned>(inv::kVanillaSlots))
            return remap[index];
        return index < static_cast<unsigned>(inv::kMaxIndex) ? s_lastRemap[index] : -1;
    }

    // Whether there is ammo for the equipped weapon (0x4DB1D0).
    int __fastcall Hook_HasAmmo(void* bag, void*)
    {
        if (!IsExtended(bag))
            return reinterpret_cast<int(__thiscall*)(void*)>(s_origHasAmmo)(bag);
        int eq = Equipped(bag);
        if (eq < 0 || eq >= inv::kMaxIndex)
            return 0;
        int32_t ammo = AmmoFor(Items(bag)[eq].id);
        if (ammo == 0)
            return 0;
        for (int p = 0; p < s_slots; p++)
        {
            const Item& it = Items(bag)[inv::SlotIndex(p)];
            if (it.id == ammo && it.count != 0)
                return 1;
        }
        return 0;
    }

    int __fastcall Hook_FindEmpty(void* bag, void*)
    {
        if (!IsExtended(bag))
            return reinterpret_cast<int(__thiscall*)(void*)>(s_origFindEmpty)(bag);
        for (int p = 0; p < s_slots; p++)
            if (Items(bag)[inv::SlotIndex(p)].id == 0)
                return inv::SlotIndex(p);
        return -1;
    }

    int __fastcall Hook_CountFree(void* bag, void*)
    {
        if (!IsExtended(bag))
            return reinterpret_cast<int(__thiscall*)(void*)>(s_origCountFree)(bag);
        int n = 0;
        for (int p = 0; p < s_slots; p++)
            n += Items(bag)[inv::SlotIndex(p)].id == 0 ? 1 : 0;
        return n;
    }

    int __fastcall Hook_FindItem(void* bag, void*, int id)
    {
        if (!IsExtended(bag))
            return reinterpret_cast<int(__thiscall*)(void*, int)>(s_origFindItem)(bag, id);
        for (int p = 0; p < s_slots; p++)
            if (Items(bag)[inv::SlotIndex(p)].id == id)
                return inv::SlotIndex(p);
        return -1;
    }

    // Whether count more of id fit on the stacks of id in the bag (0x4DBC70).
    int __fastcall Hook_CanStack(void* bag, void*, int id, unsigned count)
    {
        if (!IsExtended(bag))
            return reinterpret_cast<int(__thiscall*)(void*, int, unsigned)>(s_origCanStack)(bag, id, count);
        if (StackType(id) == -1)
            return 0;
        int max = MaxCount(id);
        unsigned room = 0;
        for (int p = 0; p < s_slots; p++)
        {
            const Item& it = Items(bag)[inv::SlotIndex(p)];
            if (it.id == id)
            {
                room += static_cast<unsigned>(max - it.count);
                if (count <= room)
                    return 1;
            }
        }
        return 0;
    }

    // Adds count of id to the stacks that take it, filling them in slot order (0x4DC070).
    void __fastcall Hook_StackAdd(void* bag, void*, int id, int count)
    {
        if (!IsExtended(bag))
        {
            reinterpret_cast<void(__thiscall*)(void*, int, int)>(s_origStackAdd)(bag, id, count);
            return;
        }
        int type = StackType(id);
        if (type == -1)
            return;
        auto table = reinterpret_cast<const int32_t*>(kStackTable);
        for (int p = 0; p < s_slots; p++)
        {
            Item& it = Items(bag)[inv::SlotIndex(p)];
            int cls = StackClass(it.id);
            if (cls == -1 || it.count == 0xFFFF)
                continue;
            int cap = table[type * 15 + cls];
            if (cap == 0)
                continue;
            if (count <= cap - it.count)
            {
                if (it.id == 0)
                    it.id = id;
                it.count += count;
                return;
            }
            if (it.id == 0)
                it.id = id;
            count -= cap - it.count;
            it.count = cap;
        }
    }

    // Reload (0x4DB6B0): fills the equipped weapon from the smallest stacks of its ammo first.
    int __fastcall Hook_Reload(void* bag, void*)
    {
        if (!IsExtended(bag))
            return reinterpret_cast<int(__thiscall*)(void*)>(s_origReload)(bag);
        int eq = Equipped(bag);
        if (eq < 0 || eq >= inv::kMaxIndex)
            return 0;
        Item& weapon = Items(bag)[eq];
        int32_t ammo = AmmoFor(weapon.id);
        if (ammo == 0)
            return 0;
        Item* stacks[inv::kMaxSlots];
        int n = 0;
        for (int p = 0; p < s_slots; p++)
        {
            Item& it = Items(bag)[inv::SlotIndex(p)];
            if (it.id == ammo && it.count != 0)
                stacks[n++] = &it;
        }
        if (n == 0)
            return 0;
        for (int i = 0; i < n - 1; i++)
        {
            int min = i;
            for (int j = i + 1; j < n; j++)
                if (static_cast<unsigned>(stacks[j]->count) < static_cast<unsigned>(stacks[min]->count))
                    min = j;
            Item* t = stacks[i];
            stacks[i] = stacks[min];
            stacks[min] = t;
        }
        int max = MaxCount(weapon.id);
        int loaded = weapon.count;
        bool emptied = false;
        for (int i = 0; i < n; i++)
        {
            Item* a = stacks[i];
            if (static_cast<unsigned>(max - loaded) < static_cast<unsigned>(a->count))
            {
                a->count -= max - loaded;
                loaded = max;
                break;
            }
            loaded += a->count;
            *a = {0, 0};
            emptied = true;
            if (loaded == max)
                break;
        }
        Items(bag)[Equipped(bag)].count = loaded;
        if (emptied)
        {
            int remap[inv::kVanillaSlots];
            OrganizeExtended(bag, remap);
        }
        return 1;
    }

    // The total count of id in a character's bag, 0 when that character is dead (0x4DD6A0, 0x5AF2C0).
    int CountItem(int charId, int id)
    {
        auto items = ItemManager();
        if (items == nullptr)
            return 0;
        int idx = (charId == 1 || charId == 2 || charId == 3) ? 0 : (charId == 5 || charId == 7) ? 1 : -1;
        if (idx < 0)
            return 0;
        void* bag = items + (s_installed ? kNewBags[idx] : kOldBags[idx]);
        auto players = *reinterpret_cast<void**>(kPlayerManager);
        if (players == nullptr)
            return 0;
        void* unit = reinterpret_cast<void*(__thiscall*)(void*)>(kPlayerUnit)(players);
        if (unit == nullptr || reinterpret_cast<int(__thiscall*)(void*)>(kUnitCharId)(unit) != charId)
            unit = reinterpret_cast<void*(__thiscall*)(void*)>(kPartnerUnit)(players);
        if (unit == nullptr || *reinterpret_cast<int32_t*>(static_cast<uint8_t*>(unit) + kUnitHp) < 1)
            return 0;
        int total = 0;
        for (int p = 0; p < SlotCount(bag); p++)
        {
            const Item& it = Items(bag)[inv::SlotIndex(p)];
            if (it.id == id)
                total += it.count;
        }
        return total;
    }

    int __fastcall Hook_CountItemItems(void*, void*, int charId, unsigned id)
    {
        return CountItem(charId, static_cast<uint16_t>(id));
    }

    int __stdcall Hook_CountItem(int charId, unsigned id) { return CountItem(charId, static_cast<uint16_t>(id)); }

    // --- Whole-bag copies ----------------------------------------------------------------------------

    void CopyOldToNew(uint8_t* items)
    {
        for (int i = 0; i < 2; i++)
        {
            uint8_t* bag = items + kNewBags[i];
            std::memcpy(bag, items + kOldBags[i], inv::kVanillaBagSize);
            std::memset(bag + inv::kVanillaBagSize, 0, inv::kBagSize - inv::kVanillaBagSize);
        }
    }

    // The vanilla bags get slots 0-5, the personal item and the equipped index (-1 if it is an extra slot).
    void CopyNewToOld(uint8_t* items)
    {
        for (int i = 0; i < 2; i++)
        {
            uint8_t* old = items + kOldBags[i];
            std::memcpy(old, items + kNewBags[i], inv::kVanillaBagSize);
            auto& eq = *reinterpret_cast<int32_t*>(old + inv::kEquippedOffset);
            if (eq >= inv::kVanillaSlots)
                eq = -1;
        }
    }

    void LogBags(const char* what)
    {
        auto items = ItemManager();
        if (items == nullptr)
            return;
        for (int i = 0; i < 2; i++)
        {
            void* bag = items + kNewBags[i];
            char line[256];
            int n = std::snprintf(line, sizeof(line), "inventory: %s: %s eq=%d [", what, i == 0 ? "Rebecca" : "Billy",
                                  Equipped(bag));
            for (int p = 0; p < s_slots && n > 0 && n < static_cast<int>(sizeof(line)); p++)
            {
                const Item& it = Items(bag)[inv::SlotIndex(p)];
                n += std::snprintf(line + n, sizeof(line) - n, "%s%d:%d", p == 0 ? "" : " ", it.id, it.count);
            }
            if (n > 0 && n < static_cast<int>(sizeof(line)))
                std::snprintf(line + n, sizeof(line) - n, "]");
            enhanced::Log("%s", line);
        }
    }

    void __fastcall Hook_ResetItems(uint8_t* items, void*)
    {
        reinterpret_cast<void(__thiscall*)(void*)>(s_origResetItems)(items);
        CopyOldToNew(items);
        LogBags("new game");
    }

    void __stdcall Hook_SlotLoad(uint8_t* items, const void* data, uint32_t slotOffset)
    {
        reinterpret_cast<void(__thiscall*)(void*, const void*)>(kItemLoad)(items, data);
        CopyOldToNew(items);
        int slot = static_cast<int>(slotOffset / kSaveSlotSize);
        if (slotOffset % kSaveSlotSize != 0 || slot < 0 || slot >= inv::kSaveSlots)
        {
            enhanced::Log("inventory: slot load: unexpected slot offset 0x%X; extra slots left empty", slotOffset);
            return;
        }
        Lock lock;
        const auto& saved = s_saves.slots[slot];
        if (!saved.used)
            return;
        for (int i = 0; i < 2; i++)
        {
            void* bag = items + kNewBags[i];
            for (int e = 0; e < inv::kExtraSlots; e++)
                if (inv::kVanillaSlots + e < s_slots)
                    Items(bag)[inv::kExtraIndices[e]] = saved.bags[i].extra[e];
            int eq = saved.bags[i].equipped;
            if (eq >= inv::kVanillaSlots && inv::SlotPosition(eq) >= 0 && inv::SlotPosition(eq) < s_slots)
                Equipped(bag) = eq;
        }
    }

    void EndViewsIfClosed();

    void __stdcall Hook_SlotSave(uint8_t* items, void* data, uint32_t slot)
    {
        EndViewsIfClosed();
        CopyNewToOld(items);
        reinterpret_cast<void(__thiscall*)(void*, void*)>(kItemSave)(items, data);
        if (slot >= static_cast<uint32_t>(inv::kSaveSlots))
        {
            enhanced::Log("inventory: slot save: unexpected slot %u; extra slots not saved", slot);
            return;
        }
        Lock lock;
        auto& saved = s_saves.slots[slot];
        saved.used = true;
        for (int i = 0; i < 2; i++)
        {
            void* bag = items + kNewBags[i];
            saved.bags[i].equipped = Equipped(bag);
            for (int e = 0; e < inv::kExtraSlots; e++)
                saved.bags[i].extra[e] = Items(bag)[inv::kExtraIndices[e]];
        }
        char what[32];
        std::snprintf(what, sizeof(what), "saved to slot %u", slot);
        LogBags(what);
    }

    // --- The inventory screen's views ---------------------------------------------------------------
    // The inventory screen is built for six slots: six icons per bag window, and its cursor is both the
    // slot index and the index of the icon. While it is up (room phase 5), the bag getters return a
    // vanilla-sized view of each extended bag instead: six slots from `top` (a row), the personal item
    // and the equipped index (-1 if the weapon is outside the view). The screen and everything it calls
    // work on the views as on a vanilla bag; up and down past the window's edge scroll by a row. The
    // views are written back when they scroll and when the screen has closed (the first bag request after
    // the phase changed), then the bag is organized.

    struct View
    {
        alignas(4) uint8_t bag[inv::kVanillaBagSize];
        int top;
    };
    View s_views[2];
    bool s_viewsActive = false;
    int s_shownBag = 0; // the bag in the bag window (set when the views begin)

    // The inventory screen proper (sub menu kind 0), not the item get screen (kind 1, which must see the
    // whole bag to find room for the item).
    constexpr uintptr_t kSubMenu = 0xDCEBD0;        // sSubMenu*
    constexpr size_t kSubMenuMode = 0x2C;           // 6 the inventory
    constexpr size_t kSubMenuKind = 0x30;           // 0 the inventory, 1 item get
    bool InInventoryScreen()
    {
        auto rc = *reinterpret_cast<uint8_t**>(kRoomControl);
        if (rc == nullptr || *reinterpret_cast<int32_t*>(rc + kRoomPhase) != kInventoryPhase)
            return false;
        auto sub = *reinterpret_cast<uint8_t**>(kSubMenu);
        return sub != nullptr && *reinterpret_cast<int32_t*>(sub + kSubMenuKind) == 0;
    }

    void FillView(int idx)
    {
        uint8_t* real = ItemManager() + kNewBags[idx];
        View& v = s_views[idx];
        std::memcpy(v.bag, real, inv::kVanillaBagSize);
        for (int p = 0; p < inv::kVanillaSlots; p++)
        {
            int pos = v.top + p;
            Items(v.bag)[p] = pos < s_slots ? Items(real)[inv::SlotIndex(pos)] : Item{0, 0};
        }
        int eqPos = Equipped(real) >= 0 ? inv::SlotPosition(Equipped(real)) : -1;
        Equipped(v.bag) = eqPos >= v.top && eqPos < v.top + inv::kVanillaSlots ? eqPos - v.top : -1;
    }

    void SyncView(int idx)
    {
        uint8_t* real = ItemManager() + kNewBags[idx];
        View& v = s_views[idx];
        for (int p = 0; p < inv::kVanillaSlots; p++)
        {
            int pos = v.top + p;
            if (pos < s_slots)
                Items(real)[inv::SlotIndex(pos)] = Items(v.bag)[p];
        }
        Items(real)[6] = Items(v.bag)[6]; // the personal item
        int eqPos = Equipped(real) >= 0 ? inv::SlotPosition(Equipped(real)) : -1;
        bool eqInView = eqPos >= v.top && eqPos < v.top + inv::kVanillaSlots;
        int veq = Equipped(v.bag);
        if (veq >= 0 && veq < inv::kVanillaSlots)
            Equipped(real) = inv::SlotIndex(v.top + veq);
        else if (eqInView || eqPos < 0)
            Equipped(real) = -1;
        // else: the weapon is outside the view and nothing else was equipped; it stays.
    }

    int ControlledBag();

    void BeginViews()
    {
        s_shownBag = ControlledBag();
        for (int i = 0; i < 2; i++)
        {
            s_views[i].top = 0;
            FillView(i);
        }
        s_viewsActive = true;
        enhanced::Log("inventory: screen open; bag views at slot 0");
    }

    void EndViews()
    {
        s_viewsActive = false;
        for (int i = 0; i < 2; i++)
        {
            SyncView(i);
            int remap[inv::kVanillaSlots];
            OrganizeExtended(ItemManager() + kNewBags[i], remap);
        }
        LogBags("screen closed");
    }

    // The views go back into the bags once the inventory screen has closed.
    void EndViewsIfClosed()
    {
        if (s_viewsActive && !InInventoryScreen())
        {
            Lock lock;
            if (s_viewsActive)
                EndViews();
        }
    }

    // The bag getters' result (an extended bag): its view while the inventory screen is up.
    void* __cdecl ViewFor(uint8_t* bag)
    {
        if (!IsExtended(bag))
            return bag;
        Lock lock;
        if (!InInventoryScreen())
        {
            if (s_viewsActive)
                EndViews();
            return bag;
        }
        if (!s_viewsActive)
            BeginViews();
        return s_views[bag == ItemManager() + kNewBags[0] ? 0 : 1].bag;
    }

    // The bag the bag window shows: the controlled character's.
    int ControlledBag()
    {
        auto players = *reinterpret_cast<void**>(kPlayerManager);
        if (players == nullptr)
            return 0;
        void* unit = reinterpret_cast<void*(__thiscall*)(void*)>(kPlayerUnit)(players);
        if (unit == nullptr)
            return 0;
        int charId = reinterpret_cast<int(__thiscall*)(void*)>(kUnitCharId)(unit);
        return (charId == 5 || charId == 7) ? 1 : 0;
    }

    int ViewTop(int idx) { return s_viewsActive ? s_views[idx].top : 0; }

    // Moves the bag window's view by a row. True if it moved (then the screen is redrawn).
    bool Scroll(uint8_t* menu, int rows)
    {
        Lock lock;
        if (!s_viewsActive)
            return false;
        int idx = ControlledBag();
        s_shownBag = idx;
        View& v = s_views[idx];
        int maxTop = s_slots - inv::kVanillaSlots;
        int top = v.top + rows * 2;
        if (top < 0 || top > maxTop)
            return false;
        SyncView(idx);
        v.top = top;
        FillView(idx);
        // The cursor stays on its row; on the second half of a two-slot item it goes to the first.
        int& cursor = *reinterpret_cast<int32_t*>(menu + kMenuCursor);
        if (cursor >= 0 && cursor < inv::kVanillaSlots && (cursor & 1) && Items(v.bag)[cursor].id == inv::kFiller)
            cursor--;
        menu[kMenuCursorHalf] = 0;
        reinterpret_cast<void(__thiscall*)(void*)>(kDrawBags)(menu);
        reinterpret_cast<int(__cdecl*)(int)>(kPlaySound)(kMoveSound);
        enhanced::Log("inventory: bag window at slot %d of %d", top, s_slots);
        return true;
    }

    // --- The bag window's grid ------------------------------------------------------------------------
    // The controlled character's bag window shows every slot at once: four rows of two for 8 slots, five
    // smaller rows for 10, in the space of the window's three rows and its Equipped box (hidden; an "E"
    // marks the equipped slot instead). The screen still works on the six-slot view above: its six cells
    // (and its cursors, which it puts on a cell's position every frame) are moved to the rows the view is
    // at, and copies of the first row's cells (mt::uGUI::duplicateInstance) show the rows outside it. A
    // copied icon draws through a texture entry of ours (the GUI's 31 are all taken). All of it runs after
    // the game draws the window (0x5E6D40, called from setupItemBag 0x5E7240 only).

    constexpr Site kDrawMainWindow = {"bag window: draw", 0x5E727E, 5, {0xE8, 0xBD, 0xFA, 0xFF, 0xFF}};
    constexpr uintptr_t kDrawWindow = 0x5E6D40;       // void __cdecl(menu, bag, window, bool controlled)
    constexpr size_t kWinBig = 0x00;                  // cGUIInstAnimation*[3], two-slot icons (i_item_b_R01-03)
    constexpr size_t kWinSmall = 0x0C;                // [6] icons (i_item_s_R01-06)
    constexpr size_t kWinNum = 0x24;                  // [6] counts (iNum_item_R01-06)
    constexpr size_t kWinEquipped[] = {0x3C, 0x40, 0x44, 0x48}; // the Equipped box: icons and counts
    constexpr size_t kWinCursors[] = {0x4C, 0x50};    // iF_item_cursor_R01 / R02 (the cursor, the combine target)
    constexpr size_t kMenuRGui = 0xF0;                // rGUI*
    constexpr uintptr_t kTexIdBig = 0xCE21BC;         // u32[3]: the window's texture ids
    constexpr uintptr_t kTexIdSmall = 0xCE21CC;       // u32[6]
    constexpr uintptr_t kSetInstActive = 0x5F0030;    // uGameGUI::setInstActiveEx: void __thiscall(menu, inst, bool)
    constexpr uintptr_t kGetObject = 0x5EF240;        // uGameGUI: obj* __thiscall(menu, inst, index)
    constexpr uintptr_t kItemNumForUI = 0x4DC290;     // cBaggage::getItemNumForUI: u32 __thiscall(bag, slot)
    constexpr uintptr_t kPrintColor = 0x4DC9C0;       // sItem: u32 __thiscall(sItem, id)
    constexpr uintptr_t kMakeColor = 0x5EF0F0;        // void __cdecl(u32* out, u32)
    constexpr uintptr_t kSetItemNum = 0x5DC090;       // uGUISubMenu::_setupItemBag_setItemNum: (menu, obj, id, n)
    constexpr int kNumColorSlot = 22;                 // the count's colour: vtable slot, void (const u32*)
    constexpr uintptr_t kItemTexture = 0x5D79B0;      // sSubMenu::getItemTexture: rTexture* __thiscall(sub, id)
    constexpr uintptr_t kAddRef = 0x71BE40;           // cResource: __thiscall(resource)
    constexpr uintptr_t kRelease = 0x71C1E0;
    constexpr uintptr_t kTextureEntry = 0x885C10;     // rGUI::getTextureFromId: entry* __thiscall(rGUI, id)
    constexpr size_t kEntrySize = 0x40;               // a texture entry: +0 id, +4 flags, +0x28 rTexture*
    constexpr size_t kEntryId = 0x00, kEntryFlags = 0x04, kEntryTexture = 0x28;
    constexpr uint32_t kEntryResized = 0x4;           // set by replaceTexture when the size differs
    constexpr size_t kObjTextureId = 0xE0;            // cGUIObjTexture: its texture id and entry
    constexpr size_t kObjTextureEntry = 0xE4;
    constexpr uint32_t kOurTextureIds = 0x7E570000;   // ids of our entries (the file's are small numbers)
    constexpr int kVanillaRows = 3;
    // The window's background (i_item_window_R, the GUI's instance 32): object 1 draws a 309x384 part of
    // text00_<lang> (rect 312,152-621,536): a top border and the first row's tiles (93 high), two more
    // rows of tiles (80 each), then the Equipped box with its label and the bottom border. It is cut
    // into pieces: the top and first row (the object itself), a row of tiles per further row and the
    // bottom (copies of the instance, their other objects hidden), each scaled like the cells.
    constexpr uint32_t kWindowInstance = 32;
    constexpr uintptr_t kGetInstance = 0x5EF150;     // uGameGUI::getInstAnimationFromIndex: (menu, index)
    constexpr uintptr_t kObjSetVisible = 0x895190;   // cGUIObject::setVisible: void __thiscall(obj, bool)
    constexpr uintptr_t kSetTextureRect = 0x894C60;  // cGUIObjTexture::setTextureRect: (obj, const float[4])
    constexpr int kTextureSizeSlot = 25;             // cGUIObjTexture "Size": vtable slot, void (const float[2])
    constexpr size_t kObjRect = 0xEC;                // float[4]: x0, y0, x1, y1
    constexpr size_t kObjSize = 0xC0;                // float[2]
    constexpr uint32_t kChildrenChanged = 0x40000;  // cGUIInstance flags: set by addChild on the parent
    constexpr uint32_t kInstVisible = 0x1;          // cGUIInstance flags: shown
    constexpr float kFirstRowTiles = 93.0f;          // the top border and the first row's tiles
    constexpr float kRowTiles = 80.0f;
    constexpr float kCellWidth = 105.0f;             // an icon's width (columns 110 apart)
    constexpr int kMaxExtraRows = inv::kMaxSlots / 2 - kVanillaRows;

    using Inst = mt::cGUIInstNull;

    template <typename T>
    T& At(void* p, size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + offset);
    }

    struct Copy
    {
        Inst* inst = nullptr;
        void* obj = nullptr;     // the icon's texture object, or the count's number object
        uint8_t* entry = nullptr; // icons: our texture entry
    };

    struct ExtraRow
    {
        Copy big;
        Copy icon[2];
        Copy num[2];
        Inst* tiles = nullptr; // the background piece for a row past the first
        void* tilesObj = nullptr;
    };

    struct Grid
    {
        uint8_t* menu = nullptr;
        void* rgui = nullptr;
        Inst* parent = nullptr;
        Inst* small0 = nullptr; // the window's first icon when the copies were made
        float smallPos[2][2];   // the first row's places (the game's)
        float numPos[2][2];
        float bigPos[2];
        float pitch = 0;        // between the game's rows
        Inst* window = nullptr; // the background
        void* windowObj = nullptr;
        float windowPos[2];
        float windowRect[4];
        float windowSize[2];
        Inst* rowTiles[2] = {};  // background pieces for rows 2 and 3 (the game's own rows)
        void* rowTilesObj[2] = {};
        Inst* bottom = nullptr;
        void* bottomObj = nullptr;
        ExtraRow extra[kMaxExtraRows];
        int extraRows = 0;
        bool ready = false;
    } s_grid;

    void SetActive(uint8_t* menu, void* inst, bool on)
    {
        if (inst != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, void*, bool)>(kSetInstActive)(menu, inst, on);
    }

    void* GetObject(uint8_t* menu, void* inst, int index)
    {
        return reinterpret_cast<void*(__thiscall*)(void*, void*, int)>(kGetObject)(menu, inst, index);
    }

    bool IsChildOf(mt::cGUIInstance* parent, mt::cGUIInstance* inst)
    {
        for (auto c = parent->mpChild; c != nullptr; c = c->mpNext)
            if (c == inst)
                return true;
        return false;
    }

    // Our entry's texture: the item's icon, as the game's replaceTexture sets one.
    void SetEntryTexture(uint8_t* entry, void* tex)
    {
        void*& slot = At<void*>(entry, kEntryTexture);
        if (slot == tex)
            return;
        if (tex != nullptr)
            reinterpret_cast<void(__thiscall*)(void*)>(kAddRef)(tex);
        void* old = slot;
        slot = tex;
        At<uint32_t>(entry, kEntryFlags) |= kEntryResized;
        if (old != nullptr)
            reinterpret_cast<void(__thiscall*)(void*)>(kRelease)(old);
    }

    void* ItemTexture(int id)
    {
        auto sub = *reinterpret_cast<void**>(kSubMenu);
        return sub != nullptr ? reinterpret_cast<void*(__thiscall*)(void*, int)>(kItemTexture)(sub, id) : nullptr;
    }

    Copy MakeCopy(uint8_t* menu, Inst* source, uint32_t texId, uint32_t ourId)
    {
        Copy c;
        auto gui = reinterpret_cast<mt::uGUI*>(menu);
        auto inst = static_cast<Inst*>(gui->duplicateInstance(source));
        if (inst == nullptr)
            return c;
        source->mpParent->addChild(inst);
        inst->setExecute(true);
        c.inst = inst;
        c.obj = GetObject(menu, inst, 1);
        if (texId != 0 && c.obj != nullptr)
        {
            auto from = reinterpret_cast<uint8_t*(__thiscall*)(void*, uint32_t)>(kTextureEntry)(At<void*>(menu, kMenuRGui), texId);
            if (from != nullptr)
            {
                c.entry = static_cast<uint8_t*>(std::calloc(1, kEntrySize));
                if (c.entry != nullptr)
                {
                    std::memcpy(c.entry, from, kEntrySize);
                    At<uint32_t>(c.entry, kEntryId) = ourId;
                    At<void*>(c.entry, kEntryTexture) = nullptr;
                    SetEntryTexture(c.entry, At<void*>(from, kEntryTexture));
                    At<uint32_t>(c.obj, kObjTextureId) = ourId;
                    At<uint8_t*>(c.obj, kObjTextureEntry) = c.entry;
                }
            }
        }
        return c;
    }

    // Forgets the copies of an earlier GUI (the unit and its instances are gone with it; our texture
    // entries keep a reference to their icons, which is let go).
    void DropGrid()
    {
        for (auto& r : s_grid.extra)
        {
            for (Copy* c : {&r.big, &r.icon[0], &r.icon[1], &r.num[0], &r.num[1]})
            {
                if (c->entry != nullptr)
                {
                    SetEntryTexture(c->entry, nullptr);
                    // The entry stays allocated: an instance of a GUI that is still alive could point at it.
                }
                *c = Copy{};
            }
        }
        s_grid.ready = false;
        s_grid.extraRows = 0;
        s_grid.rowTiles[0] = s_grid.rowTiles[1] = s_grid.bottom = nullptr;
    }

    // A copy of the window's background, as a piece: only its texture object shows.
    Inst* MakePiece(uint8_t* menu, void*& obj)
    {
        auto gui = reinterpret_cast<mt::uGUI*>(menu);
        auto inst = static_cast<Inst*>(gui->duplicateInstance(s_grid.window));
        obj = nullptr;
        if (inst == nullptr)
            return nullptr;
        // Right after the background in its parent's children, so that it draws before the cells
        // (Null_item_R, a later child); addChild (0x8758D0) would append it after them. The same links.
        auto parent = s_grid.window->mpParent;
        inst->mpParent = parent;
        inst->mpNext = s_grid.window->mpNext;
        s_grid.window->mpNext = inst;
        parent->mFlags |= kChildrenChanged;
        inst->setExecute(true);
        obj = GetObject(menu, inst, 1);
        for (int i = 2; i < 4; i++)
        {
            void* other = GetObject(menu, inst, i);
            if (other != nullptr)
                reinterpret_cast<void(__thiscall*)(void*, bool)>(kObjSetVisible)(other, false);
        }
        return obj != nullptr ? inst : nullptr;
    }

    // Shows texture rows [y0, y1) of the background's part at height (y1 - y0) * s, at y in the window.
    void SetPiece(Inst* inst, void* obj, float y0, float y1, float y, float s)
    {
        if (inst == nullptr || obj == nullptr)
            return;
        const float* r = s_grid.windowRect;
        const float rect[4] = {r[0], r[1] + y0, r[2], r[1] + y1};
        const float size[2] = {s_grid.windowSize[0], (y1 - y0) * s};
        reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetTextureRect)(obj, rect);
        auto vtable = *reinterpret_cast<void***>(obj);
        reinterpret_cast<void(__thiscall*)(void*, const float*)>(vtable[kTextureSizeSlot])(obj, size);
        inst->setPositionX(s_grid.windowPos[0]);
        inst->setPositionY(s_grid.windowPos[1] + y);
    }

    bool SetupGrid(uint8_t* menu, uint8_t* window)
    {
        auto small = &At<Inst*>(window, kWinSmall);
        auto big = &At<Inst*>(window, kWinBig);
        auto num = &At<Inst*>(window, kWinNum);
        void* rgui = At<void*>(menu, kMenuRGui);
        if (small[0] == nullptr || small[2] == nullptr || big[0] == nullptr || num[0] == nullptr || rgui == nullptr ||
            small[0]->mpParent == nullptr)
            return false;
        // The same GUI as last time, with our copies still in it.
        if (s_grid.ready && s_grid.menu == menu && s_grid.rgui == rgui && s_grid.small0 == small[0] &&
            (s_grid.extraRows == 0 || IsChildOf(s_grid.parent, s_grid.extra[0].icon[0].inst)))
            return true;
        DropGrid();
        s_grid.menu = menu;
        s_grid.rgui = rgui;
        s_grid.small0 = small[0];
        s_grid.parent = static_cast<Inst*>(small[0]->mpParent);
        for (int c = 0; c < 2; c++)
        {
            s_grid.smallPos[c][0] = small[c]->mPositionX;
            s_grid.smallPos[c][1] = small[c]->mPositionY;
            s_grid.numPos[c][0] = num[c]->mPositionX;
            s_grid.numPos[c][1] = num[c]->mPositionY;
        }
        s_grid.bigPos[0] = big[0]->mPositionX;
        s_grid.bigPos[1] = big[0]->mPositionY;
        s_grid.pitch = small[2]->mPositionY - small[0]->mPositionY;
        s_grid.window = static_cast<Inst*>(
            reinterpret_cast<mt::cGUIInstAnimation*(__thiscall*)(void*, uint32_t)>(kGetInstance)(menu, kWindowInstance));
        s_grid.windowObj = s_grid.window != nullptr ? GetObject(menu, s_grid.window, 1) : nullptr;
        if (s_grid.windowObj == nullptr)
            return false;
        s_grid.windowPos[0] = s_grid.window->mPositionX;
        s_grid.windowPos[1] = s_grid.window->mPositionY;
        std::memcpy(s_grid.windowRect, &At<float>(s_grid.windowObj, kObjRect), sizeof(s_grid.windowRect));
        std::memcpy(s_grid.windowSize, &At<float>(s_grid.windowObj, kObjSize), sizeof(s_grid.windowSize));
        enhanced::Log("inventory: grid: background at (%.0f, %.0f), %.0fx%.0f, texture rect %.0f,%.0f-%.0f,%.0f",
                      s_grid.windowPos[0], s_grid.windowPos[1], s_grid.windowSize[0], s_grid.windowSize[1],
                      s_grid.windowRect[0], s_grid.windowRect[1], s_grid.windowRect[2], s_grid.windowRect[3]);
        for (int i = 0; i < 2; i++)
        {
            s_grid.rowTiles[i] = MakePiece(menu, s_grid.rowTilesObj[i]);
            if (s_grid.rowTiles[i] == nullptr)
                return false;
        }
        s_grid.bottom = MakePiece(menu, s_grid.bottomObj);
        if (s_grid.bottom == nullptr)
            return false;
        enhanced::Log("inventory: grid: icons at (%.1f, %.1f) (%.1f, %.1f), counts at (%.1f, %.1f), two-slot at "
                      "(%.1f, %.1f), row pitch %.1f; count parent %s",
                      s_grid.smallPos[0][0], s_grid.smallPos[0][1], s_grid.smallPos[1][0], s_grid.smallPos[1][1],
                      s_grid.numPos[0][0], s_grid.numPos[0][1], s_grid.bigPos[0], s_grid.bigPos[1], s_grid.pitch,
                      num[0]->mpParent == small[0]->mpParent ? "the window" : "another");
        int extra = s_slots / 2 - kVanillaRows;
        uint32_t id = kOurTextureIds;
        for (int k = 0; k < extra; k++)
        {
            ExtraRow& r = s_grid.extra[k];
            r.big = MakeCopy(menu, big[0], reinterpret_cast<const uint32_t*>(kTexIdBig)[0], id++);
            for (int c = 0; c < 2; c++)
            {
                r.icon[c] = MakeCopy(menu, small[c], reinterpret_cast<const uint32_t*>(kTexIdSmall)[c], id++);
                r.num[c] = MakeCopy(menu, num[c], 0, 0);
            }
            if (r.big.entry == nullptr || r.icon[0].entry == nullptr || r.icon[1].entry == nullptr ||
                r.num[0].obj == nullptr || r.num[1].obj == nullptr)
            {
                enhanced::Log("inventory: grid: could not copy the window's cells; no grid");
                return false;
            }
            r.tiles = MakePiece(menu, r.tilesObj);
            if (r.tiles == nullptr)
            {
                enhanced::Log("inventory: grid: could not copy the window's background; no grid");
                return false;
            }
            s_grid.extraRows = k + 1;
        }
        s_grid.ready = true;
        enhanced::Log("inventory: grid: %d rows, %d copied", s_slots / 2, extra);
        return true;
    }

    // 8 slots: four rows of the game's size fill the three rows and the Equipped box; 10: five at 0.8.
    float GridScale() { return s_slots > 8 ? 0.8f : 1.0f; }

    // The place of a cell of grid row `row`, from the game's first row: rows `pitch` apart, the block of
    // both columns scaled about its middle horizontally and about the window's top. (The cells' parent,
    // Null_item_R, and the background's, Null_item_window_R, are both at 0,0.)
    void GridPoint(float x, float y, int row, float& outX, float& outY)
    {
        float s = GridScale();
        float gx = s_grid.smallPos[0][0];
        float width = s_grid.smallPos[1][0] - gx + kCellWidth;
        float gy = s_grid.windowPos[1];
        outX = gx + (x - gx) * s + (1 - s) * width / 2;
        outY = gy + (y + row * s_grid.pitch - gy) * s;
    }

    void Place(Inst* inst, const float* rowZero, int row)
    {
        if (inst == nullptr)
            return;
        float x, y;
        GridPoint(rowZero[0], rowZero[1], row, x, y);
        inst->setPositionX(x);
        inst->setPositionY(y);
        inst->setScaleX(GridScale());
        inst->setScaleY(GridScale());
    }

    // The background: the top and first row, a row of tiles per further row, and the bottom.
    void PlaceBackground(int rows)
    {
        float s = GridScale();
        float rowTiles0 = kFirstRowTiles, rowTiles1 = kFirstRowTiles + kRowTiles; // the second row's tiles
        SetPiece(s_grid.window, s_grid.windowObj, 0, rowTiles0, 0, s);
        float y = kFirstRowTiles * s;
        int k = 0;
        for (int row = 1; row < rows; row++, y += kRowTiles * s)
        {
            Inst* piece = row <= 2 ? s_grid.rowTiles[row - 1] : s_grid.extra[k].tiles;
            void* obj = row <= 2 ? s_grid.rowTilesObj[row - 1] : s_grid.extra[k].tilesObj;
            if (row > 2)
                k++;
            SetPiece(piece, obj, rowTiles0, rowTiles1, y, s);
        }
        SetPiece(s_grid.bottom, s_grid.bottomObj, y, s_grid.windowSize[1], y, 1.0f); // what is left, unscaled
    }

    void SetCount(uint8_t* menu, void* numObj, uint8_t* bag, int slotIndex, int id)
    {
        uint32_t n = reinterpret_cast<uint32_t(__thiscall*)(void*, int)>(kItemNumForUI)(bag, slotIndex);
        reinterpret_cast<void(__thiscall*)(void*, void*, int, uint32_t)>(kSetItemNum)(menu, numObj, id, n);
        uint32_t color = ItemCall<uint32_t>(kPrintColor, id);
        uint32_t made = 0;
        reinterpret_cast<void(__cdecl*)(uint32_t*, uint32_t)>(kMakeColor)(&made, color);
        auto vtable = *reinterpret_cast<void***>(numObj);
        reinterpret_cast<void(__thiscall*)(void*, const uint32_t*)>(vtable[kNumColorSlot])(numObj, &made);
    }

    // A row outside the view, as the game draws one of its rows (0x5E6D40).
    void FillExtraRow(uint8_t* menu, ExtraRow& r, uint8_t* bag, int row)
    {
        int index[2] = {inv::SlotIndex(row * 2), inv::SlotIndex(row * 2 + 1)};
        int id0 = Items(bag)[index[0]].id;
        bool twoSlot = id0 != 0 && SlotSize(id0) == 2;
        SetActive(menu, r.big.inst, twoSlot);
        if (twoSlot)
        {
            SetEntryTexture(r.big.entry, ItemTexture(id0));
            SetActive(menu, r.icon[0].inst, false);
            SetActive(menu, r.icon[1].inst, false);
            SetActive(menu, r.num[0].inst, true);
            SetActive(menu, r.num[1].inst, false);
            SetCount(menu, r.num[0].obj, bag, index[0], id0);
            return;
        }
        for (int c = 0; c < 2; c++)
        {
            int id = Items(bag)[index[c]].id;
            bool show = id != 0 && id != inv::kFiller;
            SetActive(menu, r.icon[c].inst, show);
            SetActive(menu, r.num[c].inst, show);
            if (show)
            {
                SetEntryTexture(r.icon[c].entry, ItemTexture(id));
                SetCount(menu, r.num[c].obj, bag, index[c], id);
            }
        }
    }

    struct Marker
    {
        bool on = false;
        float x = 0, y = 0; // the equipped cell's place in the cells' parent
        float scale = 1;
    } s_marker;

    // The absolute place of an instance (its parents' places added; none of them is scaled), and whether
    // it shows (it and all its parents visible).
    bool Absolute(mt::cGUIInstance* inst, float& x, float& y)
    {
        x = y = 0;
        bool shown = true;
        for (int depth = 0; inst != nullptr && depth < 12; depth++, inst = inst->mpParent)
        {
            x += static_cast<Inst*>(inst)->mPositionX;
            y += static_cast<Inst*>(inst)->mPositionY;
            shown &= (inst->mFlags & kInstVisible) != 0;
        }
        return shown;
    }

    void LayOutGrid(uint8_t* menu, uint8_t* shown, uint8_t* window)
    {
        // The bag the window shows: a view (the inventory) or a whole bag (item get).
        uint8_t* bag = nullptr;
        uint8_t* view = nullptr;
        int top = 0;
        for (int i = 0; i < 2 && bag == nullptr; i++)
        {
            if (s_viewsActive && shown == s_views[i].bag)
            {
                bag = ItemManager() + kNewBags[i];
                view = shown;
                top = s_views[i].top;
            }
            else if (shown == ItemManager() + kNewBags[i])
                bag = shown;
        }
        if (bag == nullptr || !SetupGrid(menu, window))
            return;
        int viewRow = top / 2;
        PlaceBackground(s_slots / 2);
        auto small = &At<Inst*>(window, kWinSmall);
        auto big = &At<Inst*>(window, kWinBig);
        auto num = &At<Inst*>(window, kWinNum);
        for (int i = 0; i < inv::kVanillaSlots; i++)
        {
            Place(small[i], s_grid.smallPos[i & 1], viewRow + i / 2);
            Place(num[i], s_grid.numPos[i & 1], viewRow + i / 2);
        }
        for (int r = 0; r < kVanillaRows; r++)
            Place(big[r], s_grid.bigPos, viewRow + r);
        for (size_t c : kWinCursors)
        {
            auto cursor = At<Inst*>(window, c);
            if (cursor != nullptr)
            {
                cursor->setScaleX(GridScale());
                cursor->setScaleY(GridScale());
            }
        }
        for (size_t e : kWinEquipped)
            SetActive(menu, At<void*>(window, e), false);
        int k = 0;
        for (int row = 0; row < s_slots / 2 && k < s_grid.extraRows; row++)
        {
            if (row >= viewRow && row < viewRow + kVanillaRows)
                continue;
            ExtraRow& r = s_grid.extra[k++];
            Place(r.big.inst, s_grid.bigPos, row);
            for (int c = 0; c < 2; c++)
            {
                Place(r.icon[c].inst, s_grid.smallPos[c], row);
                Place(r.num[c].inst, s_grid.numPos[c], row);
            }
            FillExtraRow(menu, r, bag, row);
        }
        // The equipped slot's cell, for the marker. The screen equips in the view; the bag has it once the
        // view is written back (see SyncView).
        s_marker.on = false;
        int pos = -1;
        int eq = Equipped(bag);
        int bagPos = eq >= 0 && eq < inv::kMaxIndex && Items(bag)[eq].id != 0 ? inv::SlotPosition(eq) : -1;
        if (view == nullptr)
            pos = bagPos;
        else if (Equipped(view) >= 0 && Equipped(view) < inv::kVanillaSlots)
            pos = Items(view)[Equipped(view)].id != 0 ? top + Equipped(view) : -1;
        else if (bagPos >= 0 && (bagPos < top || bagPos >= top + inv::kVanillaSlots))
            pos = bagPos;
        if (pos >= 0)
        {
            GridPoint(s_grid.smallPos[pos & 1][0], s_grid.smallPos[pos & 1][1], pos / 2, s_marker.x, s_marker.y);
            s_marker.scale = GridScale();
            s_marker.on = true;
        }
    }

    void __cdecl Hook_DrawMainWindow(uint8_t* menu, uint8_t* bag, uint8_t* window, bool controlled)
    {
        reinterpret_cast<void(__cdecl*)(void*, void*, void*, bool)>(kDrawWindow)(menu, bag, window, controlled);
        enhanced::Guarded([&] {
            Lock lock;
            LayOutGrid(menu, bag, window);
        });
    }

    // The "E" on the equipped slot's cell (Direct3D overlay, debugdraw.cpp) while the inventory shows the
    // bag window. Its place is the icon's origin, in GUI space (1280x720) scaled to the back buffer.
    constexpr float kMarkerDx = 4, kMarkerDy = 2; // from the icon's top left corner
    int __cdecl OverlayShapes(enhanced::debugdraw::OverlayShape* out, int max)
    {
        if (!s_marker.on || max < 5)
            return 0;
        auto sub = *reinterpret_cast<uint8_t**>(kSubMenu);
        // The inventory proper: the item get screen (kind 1) covers the window with the item.
        if (sub == nullptr || *reinterpret_cast<int32_t*>(sub + kSubMenuMode) != 6 ||
            *reinterpret_cast<int32_t*>(sub + kSubMenuKind) != 0)
            return 0;
        // Where the window is now (it slides in and out) and whether it shows.
        float px, py;
        if (s_grid.window == nullptr || !s_grid.ready || !Absolute(s_grid.window, px, py))
            return 0;
        Absolute(s_grid.parent, px, py);
        float s = s_marker.scale;
        float x0 = (px + s_marker.x + kMarkerDx * s) / 1280.0f, y0 = (py + s_marker.y + kMarkerDy * s) / 720.0f;
        float w = 9.0f * s / 1280.0f, h = 14.0f * s / 720.0f, t = 2.5f * s / 1280.0f, th = 2.5f * s / 720.0f;
        using enhanced::debugdraw::Shape;
        const uint32_t ink = 0xFFE8D8B0u;
        int n = 0;
        out[n++] = {x0 - 2.5f * t, y0 - 2.5f * th, x0 + w + 2.5f * t, y0 + h + 2.5f * th, 0xC0000000u, Shape::Rect};
        out[n++] = {x0, y0, x0 + t, y0 + h, ink, Shape::Rect};
        out[n++] = {x0, y0, x0 + w, y0 + th, ink, Shape::Rect};
        out[n++] = {x0, y0 + (h - th) / 2, x0 + w * 0.8f, y0 + (h + th) / 2, ink, Shape::Rect};
        out[n++] = {x0, y0 + h - th, x0 + w, y0 + h, ink, Shape::Rect};
        return n;
    }

    int __cdecl Hook_ScrollUp(uint8_t* menu)
    {
        return enhanced::GuardedOr(false, [&] { return Scroll(menu, -1); }) ? 1 : 0;
    }

    void __cdecl Hook_ScrollDown(uint8_t* menu)
    {
        enhanced::Guarded([&] { Scroll(menu, 1); });
    }

    // --- Installation --------------------------------------------------------------------------------

    bool CheckSite(const Site& site)
    {
        if (std::memcmp(reinterpret_cast<const void*>(site.address), site.expect, site.length) == 0)
            return true;
        char found[3 * 11 + 1] = {};
        auto p = reinterpret_cast<const uint8_t*>(site.address);
        for (int i = 0; i < site.length; i++)
            std::snprintf(found + i * 3, 4, "%02X ", p[i]);
        enhanced::Log("inventory: error: unexpected code at 0x%08X (%s): %s", static_cast<unsigned>(site.address),
                     site.name, found);
        return false;
    }

    const Site* const kAllSites[] = {&kAllocSize, &kGetBagBilly, &kGetBagRebecca, &kPlayerBagBilly, &kPlayerBagRebecca,
                                     &kPartnerBagBilly, &kPartnerBagRebecca, &kOrganize, &kHasAmmo, &kFindEmpty,
                                     &kCountFree, &kReload, &kCanStack, &kFindItem, &kStackAdd, &kRemapRead,
                                     &kCountItem, &kCountItem2, &kResetItems, &kAddRange, &kLoadCall, &kSaveCall,
                                     &kCursorUp, &kCursorDown, &kDrawMainWindow};

    struct Patch
    {
        uintptr_t address;
        std::vector<uint8_t> bytes;
    };

    Patch Jump(const Site& site, uintptr_t target)
    {
        Patch p{site.address, std::vector<uint8_t>(site.length)};
        enhanced::x86::BranchAt(p.bytes.data(), site.length, site.address, target, false);
        return p;
    }

    Patch Call(const Site& site, uintptr_t target)
    {
        Patch p{site.address, std::vector<uint8_t>(site.length)};
        enhanced::x86::BranchAt(p.bytes.data(), site.length, site.address, target, true);
        return p;
    }

    template <typename F>
    uintptr_t Fn(F f)
    {
        return reinterpret_cast<uintptr_t>(f);
    }

    // eax = ViewFor(reg + offset), then the getter's own epilogue.
    uintptr_t BagReturn(uint8_t modrmBase, size_t offset, const uint8_t* epilogue, size_t epilogueLength)
    {
        return s_arena.Make([&](Emitter& e) {
            e.Byte(0x8D);
            e.Byte(static_cast<uint8_t>(0x80 | modrmBase)); // lea eax,[reg+disp32]
            e.Dword(static_cast<uint32_t>(offset));
            e.Push(Eax);
            e.Call(Fn(&ViewFor));
            e.AddEsp(4);
            e.Bytes(epilogue, epilogueLength);
        });
    }

    // The bounds checks before calls to the array assert in [start, end): `cmp r32,6` (83 F8+r 06) or
    // `cmp dword [r32+disp8],6`, then `jb/jae` past or to `push 0xCB57AC; push 0x32; push 0xCB57D0; call assert`.
    void FindBoundsChecks(uintptr_t start, uintptr_t end, std::vector<uintptr_t>& out)
    {
        static const uint8_t kAssertPush[] = {0x68, 0xAC, 0x57, 0xCB, 0x00, 0x6A, 0x32, 0x68, 0xD0, 0x57, 0xCB, 0x00, 0xE8};
        for (uintptr_t a = start; a + sizeof(kAssertPush) + 4 < end; a++)
        {
            if (std::memcmp(reinterpret_cast<const void*>(a), kAssertPush, sizeof(kAssertPush)) != 0)
                continue;
            int32_t rel;
            std::memcpy(&rel, reinterpret_cast<const void*>(a + sizeof(kAssertPush)), 4);
            if (a + sizeof(kAssertPush) + 4 + rel != kAssert)
                continue;
            // jb rel8 (72 xx) just before the pushes, and a cmp with imm8 6 before that.
            auto p = reinterpret_cast<const uint8_t*>(a);
            if (p[-2] != 0x72)
                continue;
            if (p[-5] == 0x83 && (p[-4] & 0xF8) == 0xF8 && p[-3] == 0x06)
                out.push_back(a - 3); // cmp r32,6
            else if (p[-6] == 0x83 && (p[-5] & 0xC0) == 0x40 && (p[-5] & 0x38) == 0x38 && p[-3] == 0x06)
                out.push_back(a - 3); // cmp dword [r32+disp8],6
        }
    }
}

namespace enhanced
{
    void InstallInventory()
    {
        InitializeCriticalSection(&s_lock);
        bool ok = true;
        for (const Site* s : kAllSites)
            ok &= CheckSite(*s);
        s_sitesOk = ok;
        int setting = InventorySizeSetting();
        if (!ok)
        {
            Log("inventory: error: game code differs from the Jan 28 2025 build; the inventory stays at 6 slots");
            return;
        }
        if (setting == inv::kVanillaSlots || !inv::ValidSize(setting))
        {
            Log("inventory: %d slots (vanilla); nothing installed", inv::kVanillaSlots);
            return;
        }
        if (!s_arena.Init(0x1000))
        {
            Log("inventory: error: VirtualAlloc failed (%lu); the inventory stays at 6 slots", GetLastError());
            return;
        }

        std::vector<Patch> patches;
        bool made = true;
        auto original = [&](const Site& site, uintptr_t& out) {
            out = OriginalOf(site);
            made &= out != 0;
        };
        original(kOrganize, s_origOrganize);
        original(kHasAmmo, s_origHasAmmo);
        original(kFindEmpty, s_origFindEmpty);
        original(kCountFree, s_origCountFree);
        original(kReload, s_origReload);
        original(kCanStack, s_origCanStack);
        original(kFindItem, s_origFindItem);
        original(kStackAdd, s_origStackAdd);
        original(kResetItems, s_origResetItems);

        {
            Patch p{kAllocSize.address, {0x68, 0, 0, 0, 0}};
            uint32_t size = static_cast<uint32_t>(kItemSize);
            std::memcpy(p.bytes.data() + 1, &size, 4);
            patches.push_back(p);
        }
        const uint8_t kRet4[] = {0xC2, 0x04, 0x00};
        const uint8_t kEsiEpilogue[] = {0x5E, 0x83, 0xC4, 0x08, 0xC3};
        auto bagReturn = [&](const Site& site, uint8_t reg, size_t offset, const uint8_t* epi, size_t epiLength) {
            uintptr_t t = BagReturn(reg, offset, epi, epiLength);
            made &= t != 0;
            patches.push_back(Jump(site, t));
        };
        bagReturn(kGetBagBilly, Ecx, kNewBags[1], kRet4, sizeof(kRet4));
        bagReturn(kGetBagRebecca, Ecx, kNewBags[0], kRet4, sizeof(kRet4));
        bagReturn(kPlayerBagBilly, Esi, kNewBags[1], kEsiEpilogue, sizeof(kEsiEpilogue));
        bagReturn(kPlayerBagRebecca, Esi, kNewBags[0], kEsiEpilogue, sizeof(kEsiEpilogue));
        bagReturn(kPartnerBagBilly, Esi, kNewBags[1], kEsiEpilogue, sizeof(kEsiEpilogue));
        bagReturn(kPartnerBagRebecca, Esi, kNewBags[0], kEsiEpilogue, sizeof(kEsiEpilogue));

        patches.push_back(Jump(kOrganize, Fn(&Hook_Organize)));
        patches.push_back(Jump(kHasAmmo, Fn(&Hook_HasAmmo)));
        patches.push_back(Jump(kFindEmpty, Fn(&Hook_FindEmpty)));
        patches.push_back(Jump(kCountFree, Fn(&Hook_CountFree)));
        patches.push_back(Jump(kReload, Fn(&Hook_Reload)));
        patches.push_back(Jump(kCanStack, Fn(&Hook_CanStack)));
        patches.push_back(Jump(kFindItem, Fn(&Hook_FindItem)));
        patches.push_back(Jump(kStackAdd, Fn(&Hook_StackAdd)));
        patches.push_back(Jump(kRemapRead, Fn(&Hook_RemapRead)));
        patches.push_back(Jump(kCountItem, Fn(&Hook_CountItemItems)));
        patches.push_back(Jump(kCountItem2, Fn(&Hook_CountItem)));
        patches.push_back(Jump(kResetItems, Fn(&Hook_ResetItems)));
        patches.push_back({kAddRange.address, {0x83, 0xFE, static_cast<uint8_t>(inv::kMaxIndex)}});

        // Slot load: esi = slot * 0x1C850; [esp+4] = the slot's item data. Hook_SlotLoad(ecx, data, esi).
        uintptr_t t = s_arena.Make([](Emitter& e) {
            e.Push(Esi);
            e.PushEspDisp(8);
            e.Push(Ecx);
            e.Call(Fn(&Hook_SlotLoad));
            e.Ret(4);
        });
        made &= t != 0;
        patches.push_back(Call(kLoadCall, t));
        // Slot save: the slot (the save function's argument) is at [esp+0x1C] in the trampoline.
        t = s_arena.Make([](Emitter& e) {
            e.PushEspDisp(0x1C);
            e.PushEspDisp(8);
            e.Push(Ecx);
            e.Call(Fn(&Hook_SlotSave));
            e.Ret(4);
        });
        made &= t != 0;
        patches.push_back(Call(kSaveCall, t));

        // Bag window cursor up from the top row: scroll up if the view can, else the game's way (the tabs).
        t = s_arena.Make([](Emitter& e) {
            static const uint8_t kReplay[] = {0x8B, 0x8F, 0xB4, 0x02, 0x00, 0x00, 0x83, 0xC1, 0xFE}; // mov ecx,[edi+2B4]; add ecx,-2
            e.Bytes(kReplay, sizeof(kReplay));
            e.Jcc(Jns, kCursorUpMove);
            e.Pushad();
            e.Push(Edi);
            e.Call(Fn(&Hook_ScrollUp));
            e.AddEsp(4);
            static const uint8_t kKeepEax[] = {0x89, 0x44, 0x24, 0x1C}; // mov [esp+1C],eax (popad's eax)
            e.Bytes(kKeepEax, sizeof(kKeepEax));
            e.Popad();
            e.Test(Eax);
            e.Jcc(Jnz, kCursorNoMove);
            e.Jmp(kCursorUpTabs);
        });
        made &= t != 0;
        patches.push_back(Jump(kCursorUp, t));
        // Down from the bottom row (the jge to no-move): scroll down if the view can.
        t = s_arena.Make([](Emitter& e) {
            e.Pushad();
            e.Push(Edi);
            e.Call(Fn(&Hook_ScrollDown));
            e.AddEsp(4);
            e.Popad();
            e.Jmp(kCursorNoMove);
        });
        made &= t != 0;
        patches.push_back(Call(kDrawMainWindow, Fn(&Hook_DrawMainWindow)));
        {
            Patch p{kCursorDown.address, std::vector<uint8_t>(kCursorDown.length)};
            enhanced::x86::JccAt(p.bytes.data(), kCursorDown.length, kCursorDown.address, Jge, t);
            patches.push_back(p);
        }

        std::vector<uintptr_t> bounds;
        FindBoundsChecks(kBagCodeStart, kBagCodeEnd, bounds);
        for (uintptr_t b : bounds)
            patches.push_back({b, {static_cast<uint8_t>(inv::kMaxIndex)}});

        if (!made)
        {
            Log("inventory: error: trampoline space exhausted; the inventory stays at 6 slots");
            return;
        }
        // The game hasn't made sItem yet (it is created with the game's systems), so its size can change.
        if (ItemManager() != nullptr)
        {
            Log("inventory: error: sItem already exists; the inventory stays at 6 slots");
            return;
        }
        size_t written = 0;
        for (const auto& p : patches)
        {
            if (!WriteMemory(reinterpret_cast<void*>(p.address), p.bytes.data(), p.bytes.size()))
            {
                Log("inventory: error: could not patch 0x%08X; the game may be unstable", static_cast<unsigned>(p.address));
                return;
            }
            written++;
        }
        s_slots = setting;
        s_installed = true;
        enhanced::debugdraw::SetOverlayProvider(&OverlayShapes);
        Log("inventory: %d slots: installed %zu patches (%zu bounds checks raised)", s_slots, written, bounds.size());
    }

    bool InventoryInstalled() { return s_installed; }
    bool InventorySitesOk() { return s_sitesOk; }
    int InventorySlots() { return s_installed ? s_slots : inv::kVanillaSlots; }

    void InventoryTick()
    {
        if (s_installed)
            EndViewsIfClosed();
    }

    uint8_t* CharacterBag(int character)
    {
        EndViewsIfClosed();
        auto items = ItemManager();
        if (items == nullptr || character < 0 || character > 1)
            return nullptr;
        return items + (s_installed ? kNewBags[character] : kOldBags[character]);
    }

    size_t InventoryReadSaveBlock(const uint8_t* file, size_t size)
    {
        if (!s_installed || file == nullptr)
            return 0;
        Lock lock;
        size_t n = inv::ReadSaveBlock(file, size, s_saves);
        int used = 0;
        for (const auto& s : s_saves.slots)
            used += s.used ? 1 : 0;
        if (n != 0)
            Log("inventory: read save data; IBAG block with %d slots", used);
        return n;
    }

    void InventoryAppendSaveBlock(std::vector<uint8_t>& tail)
    {
        if (!s_installed)
            return;
        Lock lock;
        size_t at = tail.size();
        tail.resize(at + inv::kSaveBlockBytes);
        inv::WriteSaveBlock(s_saves, tail.data() + at);
    }
}
