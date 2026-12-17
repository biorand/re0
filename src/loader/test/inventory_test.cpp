#include "enhanced/inventory_logic.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace enhanced::inventory;

namespace
{
    int g_failures = 0;

    void Fail(const char* expr, int line)
    {
        std::fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, line, expr);
        ++g_failures;
    }

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
            Fail(#expr, __LINE__);                                                                                     \
    } while (false)

    constexpr int32_t kHandgun = 4;
    constexpr int32_t kShotgun = 6; // two-slot
    constexpr int32_t kHandgunAmmo = 32;
    constexpr int32_t kGreenHerb = 43;
    constexpr int32_t kFirstAid = 53;
    constexpr int32_t kRebecca = 1;

    // Item rules for the test: shotgun two-slot, weapons (id < 25) stack to 15, everything equippable
    // except the herb.
    const ItemRules kRules{
        [](void*, int id) { return id == kShotgun ? 2 : 1; },
        [](void*, int id) { return id < 25 ? 15 : 1; },
        [](void*, int, int id) { return id == kGreenHerb ? -1 : 0; },
        nullptr,
    };

    struct Bag
    {
        Item items[kMaxIndex] = {};
        int32_t equipped = -1;
    };

    std::vector<int32_t> Ids(const Bag& bag, int slots)
    {
        std::vector<int32_t> ids;
        for (int p = 0; p < slots; p++)
            ids.push_back(bag.items[SlotIndex(p)].id);
        return ids;
    }

    static_assert(kItemsOffset + 8 * kMaxIndex == kBagSize);
    static_assert(kItemsOffset + 8 * 8 == 0x44, "slot 8 right after the vanilla bag and items[7].count");

    void TestSlotIndices()
    {
        // Not the personal item (6), a file (7), add-item's "stacked" (10) or "use at once" (11).
        for (int p = 0; p < kMaxSlots; p++)
        {
            int i = SlotIndex(p);
            CHECK(i != 6 && i != 7 && i != 10 && i != 11);
            CHECK(i < kMaxIndex);
            CHECK(SlotPosition(i) == p);
            // Two-slot items start on an even position and their filler is the next index.
            if (p % 2 == 0)
                CHECK(SlotIndex(p + 1) == i + 1);
        }
        CHECK(SlotPosition(6) == -1);
        CHECK(SlotPosition(7) == -1);
    }

    void TestOrganizePacksAcrossTheExtraSlots()
    {
        Bag bag;
        bag.items[0] = {kHandgun, 15};
        bag.items[3] = {kGreenHerb, 1};
        bag.items[5] = {kFirstAid, 1};
        bag.items[8] = {kShotgun, 7};
        bag.items[9] = {kFiller, 1};
        bag.equipped = 8;
        int remap[kMaxIndex];
        Organize(bag.items, bag.equipped, kRebecca, 8, remap, kRules);
        // Two-slot items first, then the rest in order.
        CHECK((Ids(bag, 8) == std::vector<int32_t>{kShotgun, kFiller, kHandgun, kGreenHerb, kFirstAid, 0, 0, 0}));
        CHECK(remap[8] == 0);
        CHECK(remap[0] == 2);
        CHECK(remap[3] == 3);
        CHECK(remap[5] == 4);
        CHECK(bag.equipped == 0); // followed the shotgun
    }

    void TestOrganizeDropsEmptyStacks()
    {
        Bag bag;
        bag.items[0] = {kHandgunAmmo, 0}; // an empty stack (id >= 25, count 0) goes
        bag.items[1] = {kFiller, 1};      // a stray filler goes
        bag.items[8] = {kHandgun, 0};     // an empty weapon stays (it stacks to 15)
        bag.items[9] = {kGreenHerb, 1};
        int remap[kMaxIndex];
        int32_t eq = 8;
        Organize(bag.items, eq, kRebecca, 8, remap, kRules);
        CHECK((Ids(bag, 8) == std::vector<int32_t>{kHandgun, kGreenHerb, 0, 0, 0, 0, 0, 0}));
        CHECK(eq == 0);
        CHECK(remap[0] == -1);
        CHECK(remap[1] == -1);
    }

    void TestOrganizeVanillaSlots()
    {
        // With 6 slots, 8 and 9 are not part of the bag and stay as they are.
        Bag bag;
        bag.items[5] = {kFirstAid, 1};
        bag.items[8] = {kGreenHerb, 1};
        int remap[kMaxIndex];
        int32_t eq = -1;
        Organize(bag.items, eq, kRebecca, 6, remap, kRules);
        CHECK(bag.items[0].id == kFirstAid);
        CHECK(bag.items[5].id == 0);
        CHECK(bag.items[8].id == kGreenHerb);
    }

    void TestOrganizeKeepsEquippedWhenTheItemCantBeEquipped()
    {
        // As the game: if the equipped item moved to an item the character can't equip, the index stays.
        Bag bag;
        bag.items[2] = {kGreenHerb, 1};
        int remap[kMaxIndex];
        int32_t eq = 2;
        Organize(bag.items, eq, kRebecca, 8, remap, kRules);
        CHECK(remap[2] == 0);
        CHECK(eq == 2);
    }

    void TestSaveBlock()
    {
        SaveData data;
        data.slots[3].used = true;
        data.slots[3].slots = 8;
        data.slots[3].bags[0].equipped = 9;
        data.slots[3].bags[0].extra[1] = {kHandgun, 15};
        data.slots[3].bags[1].extra[0] = {kGreenHerb, 1};
        data.slots[19].used = true;

        std::vector<uint8_t> file(100, 0xAB); // whatever comes first (the vanilla data, IBOX)
        size_t at = file.size();
        file.resize(at + kSaveBlockBytes);
        WriteSaveBlock(data, file.data() + at);

        SaveData read;
        CHECK(ReadSaveBlock(file.data(), file.size(), read) == kSaveBlockBytes);
        CHECK(read.slots[3].used);
        CHECK(read.slots[3].slots == 8);
        CHECK(read.slots[19].slots == 6);
        CHECK(read.slots[3].bags[0].equipped == 9);
        CHECK(read.slots[3].bags[0].extra[1].id == kHandgun);
        CHECK(read.slots[3].bags[0].extra[1].count == 15);
        CHECK(read.slots[3].bags[1].extra[0].id == kGreenHerb);
        CHECK(read.slots[19].used);
        CHECK(!read.slots[0].used);
        CHECK(read.slots[0].bags[0].equipped == -1);

        // Not ours: a file without the block, a damaged size, a short file.
        SaveData untouched;
        untouched.slots[1].used = true;
        CHECK(ReadSaveBlock(file.data(), at, untouched) == 0);
        CHECK(untouched.slots[1].used);
        std::vector<uint8_t> bad = file;
        bad[bad.size() - 8] ^= 1;
        CHECK(ReadSaveBlock(bad.data(), bad.size(), untouched) == 0);
        CHECK(ReadSaveBlock(file.data(), 10, untouched) == 0);
        CHECK(untouched.slots[1].used);

        // A version 1 block (the 10-slot prototype's, 1480 bytes) is taken off but not read, as is version 2.
        std::vector<uint8_t> old(100, 0xAB);
        old.resize(100 + 1480, 0);
        std::memcpy(old.data() + 100, "IBAG", 4);
        PutU32(old.data() + 104, 1);
        PutU32(old.data() + 108, 20);
        PutU32(old.data() + old.size() - 8, 1480);
        std::memcpy(old.data() + old.size() - 4, "IBAG", 4);
        CHECK(ReadSaveBlock(old.data(), old.size(), untouched) == 1480);
        CHECK(untouched.slots[1].used);
    }
}

int main()
{
    TestSlotIndices();
    TestOrganizePacksAcrossTheExtraSlots();
    TestOrganizeDropsEmptyStacks();
    TestOrganizeVanillaSlots();
    TestOrganizeKeepsEquippedWhenTheItemCantBeEquipped();
    TestSaveBlock();

    if (g_failures != 0)
    {
        std::fprintf(stderr, "inventory_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("inventory_test: all checks passed\n");
    return 0;
}
