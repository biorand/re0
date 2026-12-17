// Larger inventory (prototype): 8 slots per character instead of 6, from Options > Enhanced >
// Inventory size (applied when the game starts). See inventory_logic.h for the slot indices and the
// save block, and the Inventory Size wiki page.
//
// Memory. Each character's bag is a 0x40-byte struct inside sItem (*0xDCBF44): Rebecca's at +0x20,
// Billy's at +0x60, packed, so they can't grow where they are. sItem is made bigger instead (its
// allocation at 0x59D842, 0xA4 bytes) and two 0x54-byte bags follow the vanilla fields: Rebecca's at
// +0xA4, Billy's at +0xF8. Every getter of a character's bag (0x4DC8B0 by character, 0x4DC8E0 the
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
#include "submenu.h"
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
    // Set slot (cBaggage::ChangeItem) and clear slot (DelItem) handle 7 (a file) and 6 (the personal item)
    // first; past them, `jb` on the flags of `cmp index,6` skips the array assert, so an index past 6 asserts.
    // The jb becomes a jmp (slots 8 and 9 are past 6).
    constexpr Site kSetSlotBound = {"set slot: index check", 0x4DAF55, 2, {0x72, 0x14}};
    constexpr Site kClearSlotBound = {"clear slot: index check", 0x4DB29B, 2, {0x72, 0x14}};
    // Add item: `cmp esi,6; jae fail` after the check for room. The extra slots are past 6.
    constexpr Site kAddRange = {"add item: slot range", 0x4DB5D9, 3, {0x83, 0xFE, 0x06}};
    // The slot load and save calls of sItem's part (call 0x4DDCE0 / call 0x4DDDD0).
    constexpr Site kLoadCall = {"slot load: items", 0x612861, 5, {0xE8, 0x7A, 0xB4, 0xEC, 0xFF}};
    constexpr Site kSaveCall = {"slot save: items", 0x6138D6, 5, {0xE8, 0xF5, 0xA4, 0xEC, 0xFF}};

    // The bag code (0x4DA800-0x4DE0C0, to the end of sItem::trade at 0x4DDFC0): its tsl::array bounds
    // checks (cmp x,6 before a call to the assert, "...\tsl/array.h" at 0xCB57D0) are raised to kMaxIndex.
    constexpr uintptr_t kBagCodeStart = 0x4DA800;
    constexpr uintptr_t kBagCodeEnd = 0x4DE0C0;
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

    void SetSlots(int slots, const char* why);

    // A new game (also sItem's constructor): the setting's size.
    void __fastcall Hook_ResetItems(uint8_t* items, void*)
    {
        reinterpret_cast<void(__thiscall*)(void*)>(s_origResetItems)(items);
        CopyOldToNew(items);
        SetSlots(enhanced::InventorySizeSetting(), "new game");
        LogBags("new game");
    }

    // A save slot's load: the size it was saved with (6 without our block), and its slots 8 and 9.
    void __stdcall Hook_SlotLoad(uint8_t* items, const void* data, uint32_t slotOffset)
    {
        reinterpret_cast<void(__thiscall*)(void*, const void*)>(kItemLoad)(items, data);
        CopyOldToNew(items);
        int slot = static_cast<int>(slotOffset / kSaveSlotSize);
        if (slotOffset % kSaveSlotSize != 0 || slot < 0 || slot >= inv::kSaveSlots)
        {
            enhanced::Log("inventory: slot load: unexpected slot offset 0x%X; 6 slots", slotOffset);
            SetSlots(inv::kVanillaSlots, "loaded save");
            return;
        }
        Lock lock;
        const auto& saved = s_saves.slots[slot];
        SetSlots(saved.used ? saved.slots : inv::kVanillaSlots, "loaded save");
        if (!saved.used)
            return;
        for (int i = 0; i < 2; i++)
        {
            void* bag = items + kNewBags[i];
            for (int e = 0; e < inv::kExtraSlots; e++)
                Items(bag)[inv::kExtraIndices[e]] = saved.bags[i].extra[e];
            int eq = saved.bags[i].equipped;
            if (eq >= inv::kVanillaSlots && inv::SlotPosition(eq) >= 0)
                Equipped(bag) = eq;
        }
        LogBags("loaded save");
    }

    // A save slot's save: the size and slots 8 and 9 go into our block.
    void __stdcall Hook_SlotSave(uint8_t* items, void* data, uint32_t slot)
    {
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
        saved.slots = static_cast<uint8_t>(s_slots);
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

    // --- Slots per game ------------------------------------------------------------------------------
    // How many slots the bags have is the game's: a new game takes the Inventory size setting, a loaded
    // save the size it was saved with (6 for a save without our block), and the debug menu can change it.
    // 8 needs the inventory screen's C++ port (submenu.cpp), which knows the fourth row; without it (the
    // original screen differs from the Jan 28 2025 build's, or enhanced-debug.ini submenu_port=0) the bags
    // stay at 6. The item box works with either (itembox.cpp).

    // The inventory screen.
    constexpr uintptr_t kSubMenu = 0xDCEBD0;        // sSubMenu*
    constexpr size_t kSubMenuMode = 0x2C;           // 6 the inventory
    constexpr size_t kSubMenuKind = 0x30;           // 0 the inventory, 1 item get
    constexpr size_t kSubMenuGUI = 0x60;            // uGUISubMenu*

    // The size a game may have: 8 only with the screen's port.
    int Allowed(int slots)
    {
        return slots > inv::kVanillaSlots && enhanced::SubmenuPortInstalled() ? inv::kMaxSlots : inv::kVanillaSlots;
    }

    // Changes the bags' size. Shrinking packs each bag into its first slots (organize over the 8); what
    // doesn't fit stays in slots 8 and 9, out of sight until the size is 8 again.
    void SetSlots(int slots, const char* why)
    {
        slots = Allowed(slots);
        if (slots == s_slots)
            return;
        auto items = ItemManager();
        if (slots < s_slots && items != nullptr)
        {
            for (int i = 0; i < 2; i++)
            {
                int remap[inv::kMaxIndex];
                OrganizeExtended(items + kNewBags[i], remap);
            }
        }
        s_slots = slots;
        enhanced::Log("inventory: %d slots (%s)", s_slots, why);
        if (items != nullptr)
        {
            for (int i = 0; i < 2 && slots < inv::kMaxSlots; i++)
                for (int e = 0; e < inv::kExtraSlots; e++)
                    if (Items(items + kNewBags[i])[inv::kExtraIndices[e]].id != 0)
                        enhanced::Log("inventory: %s's slot %d keeps item %d out of sight", i == 0 ? "Rebecca" : "Billy",
                                      inv::kExtraIndices[e], Items(items + kNewBags[i])[inv::kExtraIndices[e]].id);
        }
    }

    // --- The bag windows' fourth row -----------------------------------------------------------------
    // With 8 slots both bag windows (the controlled character's and the partner's) show four rows of two,
    // where a window had three rows and its Equipped box (hidden; an "E" marks the equipped slot). The
    // game draws the first three rows (0x5E6D40, called twice by setupItemBag 0x5E7240); after each call
    // the fourth row (slots 8 and 9) is drawn in copies of the first row's cells (mt::uGUI::
    // duplicateInstance), and the window's background is cut into rows of tiles. A copied icon draws
    // through a texture entry of ours (the GUI's 31 are all taken). The screen's port reaches the copies
    // through uGUISubMenu::SlotCells (below): its cursors go onto them, the mouse is tested on them, and
    // a divide fills them.

    constexpr Site kDrawMainWindow = {"bag window: draw (controlled)", 0x5E727E, 5, {0xE8, 0xBD, 0xFA, 0xFF, 0xFF}};
    constexpr Site kDrawSubWindow = {"bag window: draw (partner)", 0x5E72BB, 5, {0xE8, 0x80, 0xFA, 0xFF, 0xFF}};
    constexpr uintptr_t kDrawWindow = 0x5E6D40;       // void __cdecl(menu, bag, window, bool controlled)
    constexpr size_t kWinBig = 0x00;                  // cGUIInstAnimation*[3], two-slot icons (i_item_b_R01-03)
    constexpr size_t kWinSmall = 0x0C;                // [6] icons (i_item_s_R01-06)
    constexpr size_t kWinNum = 0x24;                  // [6] counts (iNum_item_R01-06)
    constexpr size_t kWinEquipped[] = {0x3C, 0x40, 0x44, 0x48}; // the Equipped box: icons and counts
    constexpr size_t kMenuRGui = 0xF0;                // rGUI*
    // The windows' texture ids: [3] two-slot, [6] icons. R: the controlled character's window, L: the partner's.
    constexpr uintptr_t kTexIdBig[2] = {0xCE21BC, 0xCE21E8};
    constexpr uintptr_t kTexIdSmall[2] = {0xCE21CC, 0xCE21F8};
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
    // The windows' backgrounds (i_item_window_R and _L, the GUI's instances 32 and 9): object 1 draws a
    // 309x384 part of text00_<lang>: a top border and the first row's tiles (93 high), two more rows of
    // tiles (80 each), then the Equipped box with its label and the bottom border. It is cut into pieces:
    // the top and first row (the object itself), a row of tiles per further row and the bottom (copies of
    // the instance, their other objects hidden).
    constexpr uint32_t kWindowInstance[2] = {32, 9};
    constexpr uintptr_t kGetInstance = 0x5EF150;     // uGameGUI::getInstAnimationFromIndex: (menu, index)
    constexpr uintptr_t kObjSetVisible = 0x895190;   // cGUIObject::setVisible: void __thiscall(obj, bool)
    constexpr uintptr_t kSetTextureRect = 0x894C60;  // cGUIObjTexture::setTextureRect: (obj, const float[4])
    constexpr int kTextureSizeSlot = 25;             // cGUIObjTexture "Size": vtable slot, void (const float[2])
    constexpr size_t kObjRect = 0xEC;                // float[4]: x0, y0, x1, y1
    constexpr size_t kObjSize = 0xC0;                // float[2]
    constexpr uint32_t kChildrenChanged = 0x40000;   // cGUIInstance flags: set by addChild on the parent
    constexpr uint32_t kInstVisible = 0x1;           // cGUIInstance flags: shown
    constexpr float kFirstRowTiles = 93.0f;          // the top border and the first row's tiles
    constexpr float kRowTiles = 80.0f;
    constexpr int kRows = inv::kMaxSlots / 2;

    using Inst = mt::cGUIInstNull;

    template <typename T>
    T& At(void* p, size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + offset);
    }

    struct Copy
    {
        Inst* inst = nullptr;
        void* obj = nullptr;      // object 1: the icon's texture, or the count's number
        void* hit = nullptr;      // object 2: an icon's mouse area
        uint8_t* entry = nullptr; // icons: our texture entry
    };

    // A bag window's fourth row and background pieces.
    struct Grid
    {
        uint8_t* menu = nullptr;
        void* rgui = nullptr;
        Inst* parent = nullptr;  // the cells' parent (Null_item_R / _L)
        Inst* small0 = nullptr;  // the window's first icon when the copies were made
        float smallPos[2][2];    // the first row's places (the game's)
        float numPos[2][2];
        float bigPos[2];
        float pitch = 0;         // between the game's rows
        Inst* window = nullptr;  // the background
        void* windowObj = nullptr;
        float windowPos[2];
        float windowRect[4];
        float windowSize[2];
        Inst* rowTiles[kRows - 1] = {}; // background pieces for rows 2..4
        void* rowTilesObj[kRows - 1] = {};
        Inst* bottom = nullptr;
        void* bottomObj = nullptr;
        Copy big, icon[2], num[2]; // the fourth row
        bool ready = false;
        bool shown = false;        // laid out for 8 (else the game's own window)
    } s_grids[2];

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
        c.hit = GetObject(menu, inst, 2);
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
    void DropGrid(Grid& g)
    {
        for (Copy* c : {&g.big, &g.icon[0], &g.icon[1], &g.num[0], &g.num[1]})
        {
            if (c->entry != nullptr)
                SetEntryTexture(c->entry, nullptr); // the entry stays allocated: an old instance could point at it
            *c = Copy{};
        }
        for (auto& p : g.rowTiles)
            p = nullptr;
        g.bottom = nullptr;
        g.ready = g.shown = false;
    }

    // A copy of the window's background, as a piece: only its texture object shows.
    Inst* MakePiece(Grid& g, uint8_t* menu, void*& obj)
    {
        auto gui = reinterpret_cast<mt::uGUI*>(menu);
        auto inst = static_cast<Inst*>(gui->duplicateInstance(g.window));
        obj = nullptr;
        if (inst == nullptr)
            return nullptr;
        // Right after the background in its parent's children, so that it draws before the cells
        // (Null_item_R, a later child); addChild (0x8758D0) would append it after them. The same links.
        auto parent = g.window->mpParent;
        inst->mpParent = parent;
        inst->mpNext = g.window->mpNext;
        g.window->mpNext = inst;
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

    // Shows texture rows [y0, y1) of the background's part at y in the window.
    void SetPiece(Grid& g, Inst* inst, void* obj, float y0, float y1, float y)
    {
        if (inst == nullptr || obj == nullptr)
            return;
        const float* r = g.windowRect;
        const float rect[4] = {r[0], r[1] + y0, r[2], r[1] + y1};
        const float size[2] = {g.windowSize[0], y1 - y0};
        reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetTextureRect)(obj, rect);
        auto vtable = *reinterpret_cast<void***>(obj);
        reinterpret_cast<void(__thiscall*)(void*, const float*)>(vtable[kTextureSizeSlot])(obj, size);
        inst->setPositionX(g.windowPos[0]);
        inst->setPositionY(g.windowPos[1] + y);
    }

    // The fourth row's cell from the game's first row: `pitch` lower per row.
    void Place(Grid& g, Inst* inst, const float* rowZero, int row)
    {
        if (inst == nullptr)
            return;
        inst->setPositionX(rowZero[0]);
        inst->setPositionY(rowZero[1] + row * g.pitch);
    }

    bool SetupGrid(int w, uint8_t* menu, uint8_t* window)
    {
        Grid& g = s_grids[w];
        auto small = &At<Inst*>(window, kWinSmall);
        auto big = &At<Inst*>(window, kWinBig);
        auto num = &At<Inst*>(window, kWinNum);
        void* rgui = At<void*>(menu, kMenuRGui);
        if (small[0] == nullptr || small[2] == nullptr || big[0] == nullptr || num[0] == nullptr || rgui == nullptr ||
            small[0]->mpParent == nullptr)
            return false;
        // The same GUI as last time, with our copies still in it.
        if (g.ready && g.menu == menu && g.rgui == rgui && g.small0 == small[0] && IsChildOf(g.parent, g.icon[0].inst))
            return true;
        DropGrid(g);
        g.menu = menu;
        g.rgui = rgui;
        g.small0 = small[0];
        g.parent = static_cast<Inst*>(small[0]->mpParent);
        for (int c = 0; c < 2; c++)
        {
            g.smallPos[c][0] = small[c]->mPositionX;
            g.smallPos[c][1] = small[c]->mPositionY;
            g.numPos[c][0] = num[c]->mPositionX;
            g.numPos[c][1] = num[c]->mPositionY;
        }
        g.bigPos[0] = big[0]->mPositionX;
        g.bigPos[1] = big[0]->mPositionY;
        g.pitch = small[2]->mPositionY - small[0]->mPositionY;
        g.window = static_cast<Inst*>(
            reinterpret_cast<mt::cGUIInstAnimation*(__thiscall*)(void*, uint32_t)>(kGetInstance)(menu, kWindowInstance[w]));
        g.windowObj = g.window != nullptr ? GetObject(menu, g.window, 1) : nullptr;
        if (g.windowObj == nullptr)
            return false;
        g.windowPos[0] = g.window->mPositionX;
        g.windowPos[1] = g.window->mPositionY;
        std::memcpy(g.windowRect, &At<float>(g.windowObj, kObjRect), sizeof(g.windowRect));
        std::memcpy(g.windowSize, &At<float>(g.windowObj, kObjSize), sizeof(g.windowSize));
        for (int i = 0; i < kRows - 1; i++)
            if ((g.rowTiles[i] = MakePiece(g, menu, g.rowTilesObj[i])) == nullptr)
                return false;
        if ((g.bottom = MakePiece(g, menu, g.bottomObj)) == nullptr)
            return false;
        uint32_t id = kOurTextureIds + static_cast<uint32_t>(w) * 0x10;
        g.big = MakeCopy(menu, big[0], reinterpret_cast<const uint32_t*>(kTexIdBig[w])[0], id++);
        for (int c = 0; c < 2; c++)
        {
            g.icon[c] = MakeCopy(menu, small[c], reinterpret_cast<const uint32_t*>(kTexIdSmall[w])[c], id++);
            g.num[c] = MakeCopy(menu, num[c], 0, 0);
        }
        if (g.big.entry == nullptr || g.icon[0].entry == nullptr || g.icon[1].entry == nullptr ||
            g.num[0].obj == nullptr || g.num[1].obj == nullptr)
        {
            enhanced::Log("inventory: grid: could not copy the %s window's cells", w == 0 ? "bag" : "partner's");
            return false;
        }
        Place(g, g.big.inst, g.bigPos, kVanillaRows);
        for (int c = 0; c < 2; c++)
        {
            Place(g, g.icon[c].inst, g.smallPos[c], kVanillaRows);
            Place(g, g.num[c].inst, g.numPos[c], kVanillaRows);
        }
        g.ready = true;
        enhanced::Log("inventory: grid: the %s window's fourth row (background %.0fx%.0f at %.0f,%.0f, rect "
                      "%.0f,%.0f-%.0f,%.0f; icons %.0f,%.0f, %.0f apart)",
                      w == 0 ? "bag" : "partner's", g.windowSize[0], g.windowSize[1], g.windowPos[0], g.windowPos[1],
                      g.windowRect[0], g.windowRect[1], g.windowRect[2], g.windowRect[3], g.smallPos[0][0],
                      g.smallPos[0][1], g.pitch);
        return true;
    }

    // The background: the top and first row, a row of tiles per further row, and the bottom.
    void PlaceBackground(Grid& g)
    {
        const float rowTiles0 = kFirstRowTiles, rowTiles1 = kFirstRowTiles + kRowTiles; // the second row's tiles
        SetPiece(g, g.window, g.windowObj, 0, rowTiles0, 0);
        float y = kFirstRowTiles;
        for (int row = 1; row < kRows; row++, y += kRowTiles)
            SetPiece(g, g.rowTiles[row - 1], g.rowTilesObj[row - 1], rowTiles0, rowTiles1, y);
        SetPiece(g, g.bottom, g.bottomObj, y, g.windowSize[1], y); // what is left
    }

    // Back to the game's window (6 slots): the whole background, the copies and pieces hidden.
    void HideGrid(Grid& g, uint8_t* menu)
    {
        if (!g.shown)
            return;
        g.shown = false;
        if (!g.ready || g.menu != menu || !IsChildOf(g.parent, g.icon[0].inst))
            return;
        SetPiece(g, g.window, g.windowObj, 0, g.windowSize[1], 0);
        for (Inst* p : g.rowTiles)
            SetActive(menu, p, false);
        SetActive(menu, g.bottom, false);
        for (Copy* c : {&g.big, &g.icon[0], &g.icon[1], &g.num[0], &g.num[1]})
            SetActive(menu, c->inst, false);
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

    // Shows or hides a fourth-row icon. The game hides an empty slot's icon instance, and the mouse
    // still finds it (its mouse area keeps the place the instance was last drawn at). A copy that was
    // never drawn has no such place, so a copy stays on and only its picture hides.
    void ShowIcon(uint8_t* menu, Copy& c, bool show)
    {
        SetActive(menu, c.inst, true);
        if (c.obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, bool)>(kObjSetVisible)(c.obj, show);
    }

    // The fourth row (slots 8 and 9), as the game draws one of its rows (0x5E6D40).
    void FillFourthRow(Grid& g, uint8_t* menu, uint8_t* bag)
    {
        const int index[2] = {inv::SlotIndex(6), inv::SlotIndex(7)};
        const int id0 = Items(bag)[index[0]].id;
        const bool twoSlot = id0 != 0 && SlotSize(id0) == 2;
        SetActive(menu, g.big.inst, twoSlot);
        if (twoSlot)
        {
            SetEntryTexture(g.big.entry, ItemTexture(id0));
            ShowIcon(menu, g.icon[0], false);
            ShowIcon(menu, g.icon[1], false);
            SetActive(menu, g.num[0].inst, true);
            SetActive(menu, g.num[1].inst, false);
            SetCount(menu, g.num[0].obj, bag, index[0], id0);
            return;
        }
        for (int c = 0; c < 2; c++)
        {
            const int id = Items(bag)[index[c]].id;
            const bool show = id != 0 && id != inv::kFiller;
            ShowIcon(menu, g.icon[c], show);
            SetActive(menu, g.num[c].inst, show);
            if (show)
            {
                SetEntryTexture(g.icon[c].entry, ItemTexture(id));
                SetCount(menu, g.num[c].obj, bag, index[c], id);
            }
        }
    }

    // The "E" on a window's equipped slot.
    struct Marker
    {
        bool on = false;
        float x = 0, y = 0; // the equipped cell's place in the cells' parent
    } s_markers[2];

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

    void LayOutGrid(int w, uint8_t* menu, uint8_t* bag, uint8_t* window)
    {
        Grid& g = s_grids[w];
        s_markers[w].on = false;
        if (bag == nullptr || !IsExtended(bag) || s_slots <= inv::kVanillaSlots)
        {
            HideGrid(g, menu);
            return;
        }
        if (!SetupGrid(w, menu, window))
            return;
        g.shown = true;
        PlaceBackground(g);
        for (Inst* p : g.rowTiles)
            SetActive(menu, p, true);
        SetActive(menu, g.bottom, true);
        for (size_t e : kWinEquipped)
            SetActive(menu, At<void*>(window, e), false);
        FillFourthRow(g, menu, bag);
        // The equipped slot's cell, for the marker.
        const int eq = Equipped(bag);
        const int pos = eq >= 0 && eq < inv::kMaxIndex && Items(bag)[eq].id != 0 ? inv::SlotPosition(eq) : -1;
        if (pos >= 0)
        {
            s_markers[w].x = g.smallPos[pos & 1][0];
            s_markers[w].y = g.smallPos[pos & 1][1] + (pos / 2) * g.pitch;
            s_markers[w].on = true;
        }
    }

    void __cdecl Hook_DrawWindow(uint8_t* menu, uint8_t* bag, uint8_t* window, bool controlled)
    {
        reinterpret_cast<void(__cdecl*)(void*, void*, void*, bool)>(kDrawWindow)(menu, bag, window, controlled);
        enhanced::Guarded([&] {
            Lock lock;
            LayOutGrid(controlled ? 0 : 1, menu, bag, window);
        });
    }

    // The "E" on each window's equipped slot (Direct3D overlay, debugdraw.cpp) while the inventory shows
    // the windows. Its place is the icon's origin, in GUI space (1280x720) scaled to the back buffer.
    constexpr float kMarkerDx = 4, kMarkerDy = 2; // from the icon's top left corner
    int __cdecl OverlayShapes(enhanced::debugdraw::OverlayShape* out, int max, int width, int height)
    {
        // The inventory's 1280x720 GUI space is scaled to fit the back buffer and kept at its top: at 16:10 it
        // fills the width from the top, and the space left is below it (seen in game). A wider buffer centres it.
        if (width <= 0 || height <= 0)
            return 0;
        float guiW = static_cast<float>(width), guiH = static_cast<float>(height), guiX = 0, guiY = 0;
        if (guiW * 9 > guiH * 16)
        {
            guiW = guiH * 16 / 9;
            guiX = (width - guiW) / 2;
        }
        else
            guiH = guiW * 9 / 16;
        const float sx = guiW / 1280.0f / width, sy = guiH / 720.0f / height; // GUI units to 0..1
        const float ox = guiX / width, oy = guiY / height;
        auto sub = *reinterpret_cast<uint8_t**>(kSubMenu);
        // The inventory proper: the item get screen (kind 1) covers the windows with the item.
        if (sub == nullptr || *reinterpret_cast<int32_t*>(sub + kSubMenuMode) != 6 ||
            *reinterpret_cast<int32_t*>(sub + kSubMenuKind) != 0)
            return 0;
        // The partner's window shows the bag only while it is out (uGUISubMenu::mPartnerShown) or in an exchange;
        // otherwise the partner's commands cover it.
        auto menu = *reinterpret_cast<game::gui::uGUISubMenu**>(sub + kSubMenuGUI);
        const bool partnerBag = menu != nullptr && (menu->mPartnerShown == 1 ||
                                                    menu->mState == game::gui::uGUISubMenu::kStatePartnerBag ||
                                                    menu->mState == game::gui::uGUISubMenu::kStateDivide);
        int n = 0;
        for (int w = 0; w < 2; w++)
        {
            const Grid& g = s_grids[w];
            const Marker& m = s_markers[w];
            if (w == 1 && !partnerBag)
                continue;
            float px, py;
            // Where the window is now (it slides in and out) and whether it shows.
            if (!m.on || !g.ready || !g.shown || n + 5 > max || !Absolute(g.window, px, py))
                continue;
            Absolute(g.parent, px, py);
            const float x0 = ox + (px + m.x + kMarkerDx) * sx, y0 = oy + (py + m.y + kMarkerDy) * sy;
            const float wd = 9.0f * sx, h = 14.0f * sy, t = 2.5f * sx, th = 2.5f * sy;
            using enhanced::debugdraw::Shape;
            const uint32_t ink = 0xFFE8D8B0u;
            out[n++] = {x0 - 2.5f * t, y0 - 2.5f * th, x0 + wd + 2.5f * t, y0 + h + 2.5f * th, 0xC0000000u, Shape::Rect};
            out[n++] = {x0, y0, x0 + t, y0 + h, ink, Shape::Rect};
            out[n++] = {x0, y0, x0 + wd, y0 + th, ink, Shape::Rect};
            out[n++] = {x0, y0 + (h - th) / 2, x0 + wd * 0.8f, y0 + (h + th) / 2, ink, Shape::Rect};
            out[n++] = {x0, y0 + h - th, x0 + wd, y0 + h, ink, Shape::Rect};
        }
        return n;
    }

    // The screen port's view of the slots past six (uGUISubMenu::SlotCells): the bags' size, the slot
    // indices, and the fourth row's copies.
    class FourthRow final : public game::gui::uGUISubMenu::SlotCells
    {
    public:
        int count(game::chara::cBaggage* bag) override { return SlotCount(bag); }
        int index(int position) override { return inv::SlotIndex(position); }
        mt::cGUIInstAnimation* icon(bool main, int position) override
        {
            return static_cast<mt::cGUIInstAnimation*>(grid(main).icon[position & 1].inst);
        }
        mt::cGUIInstAnimation* pairIcon(bool main, int) override
        {
            return static_cast<mt::cGUIInstAnimation*>(grid(main).big.inst);
        }
        mt::cGUIObject* iconHit(bool main, int position) override
        {
            return static_cast<mt::cGUIObject*>(grid(main).icon[position & 1].hit);
        }
        mt::cGUIObject* pairHit(bool main, int) override { return static_cast<mt::cGUIObject*>(grid(main).big.hit); }
        mt::cGUIInstAnimation* amount(bool main, int position) override
        {
            return static_cast<mt::cGUIInstAnimation*>(grid(main).num[position & 1].inst);
        }
        mt::cGUIObject* amountNumber(bool main, int position) override
        {
            return static_cast<mt::cGUIObject*>(grid(main).num[position & 1].obj);
        }
        void setIconItem(bool main, int position, int id) override
        {
            Copy& c = grid(main).icon[position & 1];
            if (c.entry != nullptr)
                SetEntryTexture(c.entry, ItemTexture(id));
            // The copy stays active and an empty cell hides its texture (ShowIcon), so the divide's icon in an
            // empty slot 8 or 9 shows only with the texture visible.
            if (c.obj != nullptr)
                reinterpret_cast<void(__thiscall*)(void*, bool)>(kObjSetVisible)(c.obj, true);
        }

    private:
        static Grid& grid(bool main) { return s_grids[main ? 0 : 1]; }
    } s_fourthRow;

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
                                     &kCountItem, &kCountItem2, &kResetItems, &kAddRange, &kSetSlotBound, &kClearSlotBound, &kLoadCall, &kSaveCall,
                                     &kDrawMainWindow, &kDrawSubWindow};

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

    // eax = reg + offset (the big bag), then the getter's own epilogue.
    uintptr_t BagReturn(uint8_t modrmBase, size_t offset, const uint8_t* epilogue, size_t epilogueLength)
    {
        return s_arena.Make([&](Emitter& e) {
            e.Byte(0x8D);
            e.Byte(static_cast<uint8_t>(0x80 | modrmBase)); // lea eax,[reg+disp32]
            e.Dword(static_cast<uint32_t>(offset));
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

    // The inventory screen's own bounds checks on a bag slot read by its cursor (`cmp r32,6; jb`, then
    // the array assert): the combines (__combine_am, _bottle, _item, _we, executeCombine) and the item
    // check (moveItemCheck) read the cursors' slots, 8 and 9 too. Not raised: their checks on six-entry
    // arrays of their own (__combine_bottle's copy of a bag on the stack, the bag window's icons).
    struct ScreenBound
    {
        uintptr_t address; // the cmp: 83 /7 ib 06
    };
    constexpr ScreenBound kScreenBounds[] = {{0x5D9B64}, {0x5D9C41}, {0x5D9EC4}, {0x5D9F26}, {0x5DA06C},
                                             {0x5DA3D3}, {0x5DA442}, {0x5DA885}, {0x5DA8FF}, {0x5DA978},
                                             {0x5DA9C0}, {0x5DC4C4}, {0x5DDA12}};

    bool CheckScreenBound(const ScreenBound& b)
    {
        auto p = reinterpret_cast<const uint8_t*>(b.address);
        if (p[0] == 0x83 && (p[1] & 0xF8) == 0xF8 && p[2] == 0x06 && p[3] == 0x72)
            return true;
        enhanced::Log("inventory: error: unexpected code at 0x%08X (screen bounds check)", static_cast<unsigned>(b.address));
        return false;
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
        for (const ScreenBound& b : kScreenBounds)
            ok &= CheckScreenBound(b);
        s_sitesOk = ok;
        if (!ok)
        {
            Log("inventory: error: game code differs from the Jan 28 2025 build; the inventory stays at 6 slots");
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
        patches.push_back({kSetSlotBound.address, {0xEB, 0x14}});
        patches.push_back({kClearSlotBound.address, {0xEB, 0x14}});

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

        // The bag windows' draws in setupItemBag: then their fourth rows.
        patches.push_back(Call(kDrawMainWindow, Fn(&Hook_DrawWindow)));
        patches.push_back(Call(kDrawSubWindow, Fn(&Hook_DrawWindow)));

        std::vector<uintptr_t> bounds;
        FindBoundsChecks(kBagCodeStart, kBagCodeEnd, bounds);
        for (const ScreenBound& b : kScreenBounds)
            bounds.push_back(b.address + 2);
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
        s_slots = inv::kVanillaSlots;
        s_installed = true;
        enhanced::debugdraw::SetOverlayProvider(&OverlayShapes);
        Log("inventory: installed %zu patches (%zu bounds checks raised); new games get %d slots", written,
            bounds.size(), InventorySizeSetting());
    }

    bool InventoryInstalled() { return s_installed; }
    bool InventorySitesOk() { return s_sitesOk; }
    int InventorySlots() { return s_installed ? s_slots : inv::kVanillaSlots; }

    void InventorySetSlots(int slots)
    {
        if (!s_installed)
            return;
        Lock lock;
        SetSlots(slots, "debug menu");
    }

    game::gui::uGUISubMenu::SlotCells* InventorySlotCells() { return s_installed ? &s_fourthRow : nullptr; }

    uint8_t* CharacterBag(int character)
    {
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
