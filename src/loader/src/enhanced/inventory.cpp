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
// Screen. The inventory screen keeps its six-slot bag window, which scrolls by a row (see "The
// inventory screen's views" below), with a scroll bar drawn beside it (debugdraw.cpp's overlay).

#include "inventory.h"

#include "debugdraw.h"
#include "guard.h"
#include "hook.h"
#include "inventory_logic.h"
#include "loader.h"
#include "log.h"
#include "x86emit.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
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
    // The bag window's Equipped box (in 0x5E6D40, which draws a bag window): `mov edi,ecx; call 0x4DB3F0`,
    // edi = the bag. A view whose weapon is outside it has no equipped slot; the box shows the bag's.
    constexpr Site kEquippedBox = {"bag window: equipped box", 0x5E7041, 7, {0x8B, 0xF9, 0xE8, 0xA8, 0x43, 0xEF, 0xFF}};
    constexpr uintptr_t kEquippedId = 0x4DB3F0;     // int __thiscall(bag): the equipped item, 1 if none
    constexpr uintptr_t kEquippedBoxNext = 0x5E7048;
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

    // The bag the Equipped box reads: the view, or its bag when the weapon is outside the view.
    void* __cdecl EquippedBag(uint8_t* bag)
    {
        if (!s_viewsActive)
            return bag;
        for (int i = 0; i < 2; i++)
        {
            if (bag != s_views[i].bag || Equipped(bag) != -1)
                continue;
            uint8_t* real = ItemManager() + kNewBags[i];
            return Equipped(real) >= 0 ? real : bag;
        }
        return bag;
    }

    // A scroll bar beside the bag window (Direct3D overlay, debugdraw.cpp) while the inventory shows it:
    // the track spans the window's three rows, the thumb the rows in view.
    int __cdecl OverlayShapes(enhanced::debugdraw::OverlayShape* out, int max)
    {
        if (!s_viewsActive || max < 4)
            return 0;
        auto sub = *reinterpret_cast<uint8_t**>(kSubMenu);
        if (sub == nullptr)
            return 0;
        int mode = *reinterpret_cast<int32_t*>(sub + kSubMenuMode);
        if (mode != 6)
            return 0;
        int rows = s_slots / 2;
        int top = s_views[s_shownBag].top / 2;
        const float x0 = 0.8200f, x1 = 0.8256f, y0 = 0.290f, y1 = 0.622f;
        float h = y1 - y0;
        int n = 0;
        using enhanced::debugdraw::Shape;
        out[n++] = {x0 - 0.0010f, y0 - 0.0015f, x1 + 0.0010f, y1 + 0.0015f, 0xB0000000u, Shape::Rect};
        out[n++] = {x0, y0 + h * top / rows, x1, y0 + h * (top + 3) / rows, 0xF0E8D8B0u, Shape::Rect};
        if (top > 0)
            out[n++] = {x0 - 0.002f, y0 - 0.016f, x1 + 0.002f, y0 - 0.004f, 0xF0E8D8B0u, Shape::TriangleUp};
        if (top + 3 < rows)
            out[n++] = {x0 - 0.002f, y1 + 0.004f, x1 + 0.002f, y1 + 0.016f, 0xF0E8D8B0u, Shape::TriangleDown};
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
                                     &kCursorUp, &kCursorDown, &kEquippedBox};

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
        // Equipped box: eax = EquippedBag(ecx); edi = ecx = eax; call 0x4DB3F0.
        t = s_arena.Make([](Emitter& e) {
            e.Push(Ecx);
            e.Call(Fn(&EquippedBag));
            e.AddEsp(4);
            static const uint8_t kMov[] = {0x8B, 0xF8, 0x8B, 0xC8}; // mov edi,eax; mov ecx,eax
            e.Bytes(kMov, sizeof(kMov));
            e.Call(kEquippedId);
            e.Jmp(kEquippedBoxNext);
        });
        made &= t != 0;
        patches.push_back(Jump(kEquippedBox, t));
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
