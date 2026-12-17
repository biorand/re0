#pragma once

// Larger inventory (8 slots, Options > Enhanced > Inventory size): the parts with no game dependency,
// so test/inventory_test.cpp can check them.
//
// Slot indices. The game addresses a bag slot by index, items at bag + 4 + index * 8, and several
// indices mean something else in its bag code: 6 is the personal item (which really is at
// bag + 0x34, items[6]), 7 a file or map (not stored), and add-item and its check return 10 ("stacked
// onto items already in the bag") and 11 ("use it at once"). The extra slots get indices that clash
// with none of them and keep a two-slot pair on an even index: 8 and 9. In memory they follow the
// vanilla bag: +0x44, +0x4C, so code that works on one slot (set, clear, equip, use ammo, examine,
// combine) needs no change; only loops over the slots do.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace enhanced::inventory
{
    struct Item
    {
        int32_t id;
        int32_t count;
    };

    inline constexpr int kVanillaSlots = 6;
    inline constexpr int kMaxSlots = 8;
    inline constexpr int kSlotIndices[kMaxSlots] = {0, 1, 2, 3, 4, 5, 8, 9};
    inline constexpr int kMaxIndex = 10; // one past the highest slot index
    inline constexpr int kExtraIndices[kMaxSlots - kVanillaSlots] = {8, 9};

    inline constexpr size_t kItemsOffset = 0x04;
    inline constexpr size_t kEquippedOffset = 0x3C;
    inline constexpr size_t kVanillaBagSize = 0x40;
    // The vanilla bag, then items[7].count (unused) and items[8..9].
    inline constexpr size_t kBagSize = kItemsOffset + kMaxIndex * 8;
    static_assert(kBagSize == 0x54);

    inline constexpr int32_t kFiller = 180; // the second slot of a two-slot item

    // Position (0 .. slots-1, as the inventory shows them) to slot index.
    inline int SlotIndex(int position) { return kSlotIndices[position]; }

    // Slot index to position, or -1.
    inline int SlotPosition(int index)
    {
        for (int p = 0; p < kMaxSlots; p++)
            if (kSlotIndices[p] == index)
                return p;
        return -1;
    }

    inline bool ValidSize(int slots) { return slots == 6 || slots == 8; }

    // What organize needs from the game.
    struct ItemRules
    {
        int (*slotSize)(void* ctx, int id);         // 2 for two-slot items (0x4DC820)
        int (*maxCount)(void* ctx, int id);         // 0x4DC880
        int (*equipWeapon)(void* ctx, int charId, int id); // -1 if the character can't equip it (0x4DD580)
        void* ctx;
    };

    // The game's organize (0x4DA9D0) over `slots` positions of a bag whose items start at `items`
    // (indexed by slot index): drops empty stacks and stray fillers, then puts two-slot items first and
    // packs the rest, keeping their order. remap[old index] = new index or -1 (kMaxIndex entries).
    // Fixes the equipped index the way the game does.
    inline void Organize(Item* items, int32_t& equipped, int32_t charId, int slots, int* remap, const ItemRules& rules)
    {
        for (int i = 0; i < kMaxIndex; i++)
            remap[i] = -1;
        for (int p = 0; p < slots; p++)
        {
            Item& it = items[SlotIndex(p)];
            bool clear;
            if (it.id <= 0)
                clear = it.id == 0 && it.count != 0;
            else if (it.id >= 0x19)
                clear = it.count == 0 || it.id == kFiller;
            else
                clear = it.count == 0 && (rules.maxCount(rules.ctx, it.id) == 1 || it.id == 0xE);
            if (clear)
                it = {0, 0};
        }

        Item packed[kMaxSlots] = {};
        int out = 0;
        for (int pass = 0; pass < 2; pass++)
        {
            for (int p = 0; p < slots; p++)
            {
                Item& it = items[SlotIndex(p)];
                if (it.id == 0)
                    continue;
                bool two = rules.slotSize(rules.ctx, it.id) == 2;
                if (two != (pass == 0))
                    continue;
                // Two-slot items always fit in the game (it checks for two free slots before adding one);
                // if one didn't, it stays a one-slot entry rather than overrunning the bag.
                if (two && out + 2 > slots)
                    two = false;
                if (out >= slots)
                    break;
                packed[out] = it;
                remap[SlotIndex(p)] = SlotIndex(out);
                it = {0, 0};
                out++;
                if (two)
                    packed[out++] = {kFiller, 1};
            }
        }
        for (int p = 0; p < slots; p++)
            items[SlotIndex(p)] = packed[p];

        if (equipped >= 0 && equipped < kMaxIndex)
        {
            int moved = remap[equipped];
            if (moved != equipped)
            {
                if (moved == -1)
                    equipped = -1;
                else if (rules.equipWeapon(rules.ctx, charId, items[moved].id) != -1)
                    equipped = moved;
            }
        }
    }

    // --- Save data ----------------------------------------------------------------------------------
    // After everything else in data0.bin (the vanilla data, re0box's IBOX block, ...), one block:
    //   "IBAG" u32 version (3) u32 slots (20)
    //   slots x { u8 used; u8 bag size (6 or 8); 2 bags x { i32 equipped; 2 x { i32 id; i32 count } } }
    //   u32 block size (all of it, this field and the magic below included) "IBAG"
    // The bag size is the game's (Options > Enhanced > Inventory size is for new games). Other versions
    // (1: the 10-slot prototype's 4 extra slots; 2: no size) are taken off the file but not read.
    // The vanilla save holds slots 0-5, the personal item and the equipped index (-1 there when the
    // weapon is in an extra slot), so a save still loads without the mod; the extra slots are then lost.
    inline constexpr int kSaveSlots = 20;
    inline constexpr int kExtraSlots = kMaxSlots - kVanillaSlots;
    inline constexpr uint32_t kSaveVersion = 3;

    struct SavedBag
    {
        int32_t equipped = -1;
        Item extra[kExtraSlots] = {};
    };
    struct SavedSlot
    {
        bool used = false;
        uint8_t slots = kVanillaSlots; // the bags' size in that game
        SavedBag bags[2];
    };
    struct SaveData
    {
        SavedSlot slots[kSaveSlots];
    };

    inline constexpr size_t kSaveSlotBytes = 2 + 2 * (4 + kExtraSlots * 8);
    inline constexpr size_t kSaveBlockBytes = 12 + kSaveSlots * kSaveSlotBytes + 8;

    inline void PutU32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
    inline uint32_t GetU32(const uint8_t* p)
    {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return v;
    }

    // Writes the block (kSaveBlockBytes) to out.
    inline void WriteSaveBlock(const SaveData& data, uint8_t* out)
    {
        std::memcpy(out, "IBAG", 4);
        PutU32(out + 4, kSaveVersion);
        PutU32(out + 8, kSaveSlots);
        uint8_t* p = out + 12;
        for (const auto& slot : data.slots)
        {
            *p++ = slot.used ? 1 : 0;
            *p++ = slot.slots;
            for (const auto& bag : slot.bags)
            {
                PutU32(p, static_cast<uint32_t>(bag.equipped));
                p += 4;
                for (const auto& it : bag.extra)
                {
                    PutU32(p, static_cast<uint32_t>(it.id));
                    PutU32(p + 4, static_cast<uint32_t>(it.count));
                    p += 8;
                }
            }
        }
        PutU32(p, static_cast<uint32_t>(kSaveBlockBytes));
        std::memcpy(p + 4, "IBAG", 4);
    }

    // If file[0, size) ends with an IBAG block, returns its size (to take it off the file), and reads it
    // into data if it is this version's; otherwise returns 0.
    inline size_t ReadSaveBlock(const uint8_t* file, size_t size, SaveData& data)
    {
        if (size < 20 || std::memcmp(file + size - 4, "IBAG", 4) != 0)
            return 0;
        size_t blockSize = GetU32(file + size - 8);
        if (blockSize < 20 || blockSize > size)
            return 0;
        const uint8_t* p = file + size - blockSize;
        if (std::memcmp(p, "IBAG", 4) != 0)
            return 0;
        if (blockSize != kSaveBlockBytes || GetU32(p + 4) != kSaveVersion || GetU32(p + 8) != kSaveSlots)
            return blockSize;
        p += 12;
        SaveData read;
        for (auto& slot : read.slots)
        {
            slot.used = *p++ != 0;
            slot.slots = ValidSize(*p) ? *p : static_cast<uint8_t>(kVanillaSlots);
            p++;
            for (auto& bag : slot.bags)
            {
                bag.equipped = static_cast<int32_t>(GetU32(p));
                p += 4;
                for (auto& it : bag.extra)
                {
                    it.id = static_cast<int32_t>(GetU32(p));
                    it.count = static_cast<int32_t>(GetU32(p + 4));
                    p += 8;
                }
            }
        }
        data = read;
        return kSaveBlockBytes;
    }
}
