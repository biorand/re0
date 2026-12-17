#include "enhanced/itembox_list.h"
#include "enhanced/itembox_logic.h"
#include "enhanced/x86emit.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#if defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
#define ITEMBOX_TEST_RUNS_X86 1
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

using namespace enhanced::itembox;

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

    constexpr int32_t kShotgun = 6;   // two-slot
    constexpr int32_t kHookshot = 104; // two-slot
    constexpr int32_t kHandgunAmmo = 32;
    constexpr int32_t kGreenHerb = 43;
    constexpr int32_t kFirstAid = 53;
    constexpr int32_t kInkRibbon = 55;

    Item I(int32_t id, int32_t count = 1) { return Item{id, count}; }
    Item F() { return Item{kFiller, 0}; }

    std::vector<int32_t> Ids(const std::vector<Item>& items)
    {
        std::vector<int32_t> ids;
        for (const Item& i : items)
            ids.push_back(i.id);
        return ids;
    }

    std::vector<int32_t> ViewIds(const ItemBox& box)
    {
        std::vector<int32_t> ids;
        for (const Item& i : box.View().items)
            ids.push_back(i.id);
        return ids;
    }

    bool AllTwoSlotAligned(const std::vector<Item>& slots)
    {
        for (size_t i = 0; i < slots.size(); i++)
        {
            if (IsTwoSlot(slots[i].id) && (i % 2 != 0 || i + 1 >= slots.size() || !slots[i + 1].IsFiller()))
                return false;
            if (slots[i].IsFiller() && (i == 0 || !IsTwoSlot(slots[i - 1].id)))
                return false;
        }
        return true;
    }

    void TestTwoSlotIds()
    {
        const int32_t expected[] = {5, 6, 7, 8, 9, 11, 12, 23, 104};
        int n = 0;
        for (int32_t id = 0; id <= 180; id++)
            n += IsTwoSlot(id) ? 1 : 0;
        CHECK(n == 9);
        for (int32_t id : expected)
            CHECK(IsTwoSlot(id));
    }

    void TestLayout()
    {
        // Gaps are closed, order kept.
        CHECK(Ids(Layout({I(kGreenHerb), I(0, 0), I(kHandgunAmmo), I(0, 0), I(kInkRibbon)})) ==
              (std::vector<int32_t>{kGreenHerb, kHandgunAmmo, kInkRibbon}));

        // A two-slot item on an odd slot waits for the next one-slot item.
        auto slots = Layout({I(kGreenHerb), I(kShotgun), F(), I(kHandgunAmmo), I(kInkRibbon)});
        CHECK(Ids(slots) == (std::vector<int32_t>{kGreenHerb, kHandgunAmmo, kShotgun, kFiller, kInkRibbon}));
        CHECK(AllTwoSlotAligned(slots));

        // No one-slot item after it: the one before moves to the end.
        slots = Layout({I(kGreenHerb), I(kShotgun), F()});
        CHECK(Ids(slots) == (std::vector<int32_t>{kShotgun, kFiller, kGreenHerb}));
        CHECK(AllTwoSlotAligned(slots));

        // Several waiting two-slot items.
        slots = Layout({I(kGreenHerb), I(kShotgun), F(), I(kHookshot), F()});
        CHECK(Ids(slots) == (std::vector<int32_t>{kShotgun, kFiller, kHookshot, kFiller, kGreenHerb}));
        CHECK(AllTwoSlotAligned(slots));

        // A missing filler is added; an orphan filler is dropped.
        slots = Layout({I(kShotgun), I(kGreenHerb), F(), I(kInkRibbon)});
        CHECK(Ids(slots) == (std::vector<int32_t>{kShotgun, kFiller, kGreenHerb, kInkRibbon}));
        slots = Layout({F(), I(kGreenHerb)});
        CHECK(Ids(slots) == (std::vector<int32_t>{kGreenHerb}));

        // Counts are kept.
        slots = Layout({I(kHandgunAmmo, 15), I(kGreenHerb, 1)});
        CHECK(slots[0].count == 15);
    }

    void TestIsTidy()
    {
        Item tidy[6] = {I(kShotgun), F(), I(kGreenHerb), I(0, 0), I(0, 0), I(0, 0)};
        CHECK(IsTidy(tidy, 6));
        Item gap[6] = {I(kGreenHerb), I(0, 0), I(kInkRibbon), I(0, 0), I(0, 0), I(0, 0)};
        CHECK(!IsTidy(gap, 6));
        Item odd[6] = {I(kGreenHerb), I(kShotgun), F(), I(0, 0), I(0, 0), I(0, 0)};
        CHECK(!IsTidy(odd, 6));
        Item noFiller[6] = {I(kShotgun), I(kGreenHerb), I(0, 0), I(0, 0), I(0, 0), I(0, 0)};
        CHECK(!IsTidy(noFiller, 6));
        Item lastSlot[6] = {I(1), I(2), I(3), I(4), I(kInkRibbon), I(kShotgun)};
        CHECK(!IsTidy(lastSlot, 6));
    }

    std::vector<Item> Numbered(int n)
    {
        // Distinct one-slot items (ids 130..) so positions are easy to check.
        std::vector<Item> items;
        for (int i = 0; i < n; i++)
            items.push_back(I(130 + i));
        return items;
    }

    void TestScroll()
    {
        ItemBox box;
        box.SetContents(Numbered(9)); // rows: 0-1, 2-3, 4-5, 6-7, 8
        box.Open();
        CHECK(box.Top() == 0);
        CHECK(ViewIds(box) == (std::vector<int32_t>{130, 131, 132, 133, 134, 135}));

        // Not circular: no scrolling above the top.
        CHECK(!box.Scroll(-1));
        CHECK(box.Top() == 0);

        CHECK(box.Scroll(1));
        CHECK(box.Top() == 2);
        CHECK(ViewIds(box) == (std::vector<int32_t>{132, 133, 134, 135, 136, 137}));

        // Down to the row of the last item, not past it.
        CHECK(box.Scroll(1));
        CHECK(box.Scroll(1));
        CHECK(box.Top() == 6);
        CHECK(box.Scroll(1));
        CHECK(box.Top() == 8);
        CHECK(ViewIds(box) == (std::vector<int32_t>{138, 0, 0, 0, 0, 0}));
        CHECK(!box.Scroll(1));
        CHECK(box.Top() == 8);

        CHECK(box.Scroll(-10));
        CHECK(box.Top() == 0);

        // An empty box shows six empty slots and does not scroll.
        ItemBox empty;
        empty.Open();
        CHECK(ViewIds(empty) == (std::vector<int32_t>{0, 0, 0, 0, 0, 0}));
        CHECK(!empty.Scroll(1));
    }

    void TestSyncFromView()
    {
        ItemBox box;
        box.SetContents(Numbered(8));
        box.Open();
        CHECK(box.Scroll(1)); // view 132..137

        // The game takes an item out of the middle of the view and organizes it: the rest moves up and
        // the next item comes into view.
        Bag& v = box.View();
        v.items[1] = I(0, 0);
        CHECK(!box.SyncFromView()); // not tidy yet: the game hasn't organized the view
        for (int i = 1; i < 5; i++)
            v.items[i] = v.items[i + 1];
        v.items[5] = I(0, 0);
        CHECK(box.SyncFromView());
        CHECK(Ids(box.Contents()) == (std::vector<int32_t>{130, 131, 132, 134, 135, 136, 137}));
        CHECK(ViewIds(box) == (std::vector<int32_t>{132, 134, 135, 136, 137, 0}));

        // Putting an item into the free slot.
        box.View().items[5] = I(kFirstAid);
        CHECK(box.SyncFromView());
        CHECK(box.Contents().size() == 8);
        CHECK(box.Contents().back().id == kFirstAid);

        // Emptying the last rows pulls the view back up to the last item.
        ItemBox small;
        small.SetContents(Numbered(3));
        small.Open();
        CHECK(small.Scroll(1));
        CHECK(small.Top() == 2);
        small.View().items[0] = I(0, 0); // take item 132
        CHECK(small.SyncFromView());
        CHECK(small.Top() == 0);
        CHECK(ViewIds(small) == (std::vector<int32_t>{130, 131, 0, 0, 0, 0}));
    }

    void TestSyncKeepsTwoSlotAligned()
    {
        ItemBox box;
        box.SetContents({I(kGreenHerb), I(kHandgunAmmo), I(kInkRibbon)});
        box.Open();
        // The game put a shotgun into slots 4-5 of a tidy view.
        box.View().items[2] = I(kInkRibbon);
        box.View().items[3] = I(kFirstAid);
        box.View().items[4] = I(kShotgun);
        box.View().items[5] = F();
        CHECK(box.SyncFromView());
        CHECK(AllTwoSlotAligned(box.Slots()));
        CHECK(box.Contents().size() == 6);
    }

    void TestMakeRoomForTwoSlot()
    {
        // A full view: putting a shotgun in on top of an item at slot 0 needs a free row.
        ItemBox box;
        box.SetContents(Numbered(6));
        box.Open();
        CHECK(box.MakeRoomForTwoSlot(0) == 0);
        CHECK(ViewIds(box) == (std::vector<int32_t>{130, 131, 0, 0, 132, 133}));
        CHECK(box.Contents().size() == 6); // nothing left the box

        // On the last row the view moves down a row first.
        box.SetContents(Numbered(6));
        box.Open();
        CHECK(box.MakeRoomForTwoSlot(5) == 3);
        CHECK(box.Top() == 2);
        CHECK(ViewIds(box) == (std::vector<int32_t>{132, 133, 134, 135, 0, 0}));
        CHECK(box.Contents().size() == 6);

        // Already room: nothing changes.
        box.SetContents(Numbered(4));
        box.Open();
        CHECK(box.MakeRoomForTwoSlot(1) == 1);
        CHECK(ViewIds(box) == (std::vector<int32_t>{130, 131, 132, 133, 0, 0}));

        // One free slot and the cursor next to it is enough: [a b c d e _], cursor 4.
        box.SetContents(Numbered(5));
        box.Open();
        CHECK(box.MakeRoomForTwoSlot(4) == 4);
        CHECK(ViewIds(box) == (std::vector<int32_t>{130, 131, 132, 133, 134, 0}));

        // Swapping with a two-slot item: the game handles it.
        box.SetContents({I(kShotgun), F(), I(1), I(2), I(3), I(4)});
        box.Open();
        CHECK(box.MakeRoomForTwoSlot(0) == 0);
        CHECK(box.MakeRoomForTwoSlot(1) == 1);
        CHECK(ViewIds(box) == (std::vector<int32_t>{kShotgun, kFiller, 1, 2, 3, 4}));

        // After the game has placed the item and organized, the box is tidy again.
        box.SetContents(Numbered(6));
        box.Open();
        box.MakeRoomForTwoSlot(0);
        Bag& v = box.View();
        // Game: item at 0 goes to the player, the hookshot comes in and is organized to the front.
        v.items[0] = I(131);
        v.items[1] = I(kHookshot);
        v.items[2] = F();
        v.items[3] = I(0, 0);
        CHECK(!box.SyncFromView());
        Bag organized{};
        organized.items[0] = I(kHookshot);
        organized.items[1] = F();
        organized.items[2] = I(131);
        organized.items[3] = I(132);
        organized.items[4] = I(133);
        v = organized;
        CHECK(box.SyncFromView());
        CHECK(AllTwoSlotAligned(box.Slots()));
        CHECK(Ids(box.Contents()) == (std::vector<int32_t>{kHookshot, kFiller, 131, 132, 133, 134, 135}));
    }

    void TestOpenCloseAndContents()
    {
        ItemBox box;
        CHECK(!box.IsOpen());
        box.SetContents({I(kGreenHerb, 1), I(0, 0), I(kHandgunAmmo, 15)});
        CHECK(!box.IsOpen());
        CHECK(box.Contents().size() == 2);
        box.Open();
        CHECK(box.IsOpen());
        box.Scroll(1);
        box.Close();
        CHECK(!box.IsOpen());
        CHECK(box.Top() == 0);
        box.Open();
        CHECK(box.Top() == 0);
    }

    void TestSaveFormat()
    {
        // Golden bytes: re0box's layout.
        SaveBoxes boxes;
        boxes.slots[0] = {I(kShotgun, 7), F()};
        boxes.slots[19] = {I(kInkRibbon, 3)};
        auto tail = WriteTail(boxes);
        CHECK(tail.size() == 4 + 20 * 4 + 3 * 8);
        CHECK(tail[0] == 'I' && tail[1] == 'B' && tail[2] == 'O' && tail[3] == 'X');
        const uint8_t slot0[] = {2, 0, 0, 0, 6, 0, 0, 0, 7, 0, 0, 0, 180, 0, 0, 0, 0, 0, 0, 0};
        CHECK(std::memcmp(tail.data() + 4, slot0, sizeof(slot0)) == 0);
        CHECK(ReadU32(tail.data() + 4 + 20) == 0); // slot 1 is empty
        size_t slot19 = 4 + 20 + 18 * 4;
        CHECK(ReadU32(tail.data() + slot19) == 1);
        CHECK(ReadU32(tail.data() + slot19 + 4) == kInkRibbon);
        CHECK(ReadU32(tail.data() + slot19 + 8) == 3);

        SaveBoxes read;
        CHECK(ParseTail(tail.data(), tail.size(), read) == ParseResult::Ok);
        CHECK(read.slots[0] == boxes.slots[0]);
        CHECK(read.slots[19] == boxes.slots[19]);
        CHECK(read.slots[5].empty());
        CHECK(read.trailing.empty());

        // Bytes after the IBOX block survive a round trip.
        boxes.trailing = {'B', 'R', 'N', 'D', 1, 2, 3};
        tail = WriteTail(boxes);
        CHECK(ParseTail(tail.data(), tail.size(), read) == ParseResult::Ok);
        CHECK(read.trailing == boxes.trailing);
        CHECK(WriteTail(read) == tail);

        // No data after the vanilla save.
        CHECK(ParseTail(nullptr, 0, read) == ParseResult::NoBoxData);

        // Not an IBOX block, or a truncated one: kept whole, no boxes.
        const uint8_t junk[] = {'X', 'Y', 'Z', 'W', 9, 9};
        CHECK(ParseTail(junk, sizeof(junk), read) == ParseResult::Invalid);
        CHECK(read.trailing.size() == sizeof(junk));
        CHECK(read.slots[0].empty());
        boxes.trailing.clear();
        tail = WriteTail(boxes);
        CHECK(ParseTail(tail.data(), tail.size() - 1, read) == ParseResult::Invalid);
        CHECK(read.trailing.size() == tail.size() - 1);

        // A huge count is rejected rather than allocated.
        std::vector<uint8_t> huge = {'I', 'B', 'O', 'X', 0xFF, 0xFF, 0xFF, 0x7F};
        CHECK(ParseTail(huge.data(), huge.size(), read) == ParseResult::Invalid);
    }

    void TestLoadedBoxIsOrganized()
    {
        // A box saved in a broken state (by an older build or another tool) is fixed on load.
        ItemBox box;
        box.SetContents({I(kGreenHerb), I(kShotgun), I(kInkRibbon), F(), I(0, 0)});
        CHECK(AllTwoSlotAligned(box.Slots()));
        CHECK(box.Contents().size() == 4);
    }

    bool Same(const uint8_t* a, std::initializer_list<uint8_t> b)
    {
        return std::memcmp(a, b.begin(), b.size()) == 0;
    }

    void TestSettings()
    {
        Settings s = ParseSettings("# A mod\r\nitem_box=typewriter\r\nallow_leave=0\r\n");
        CHECK(s.mode == Mode::Typewriter && !s.allowLeave && s.errors.empty());

        CHECK(ParseSettings("item_box=box").mode == Mode::Box);
        CHECK(ParseSettings("item_box=BOX\nitem_box=boxes").mode == Mode::None);

        s = ParseSettings("  item_box = TypeWriter \n[section]\n; comment\nallow_leave = 1\nunknown=3\nno equals\n");
        CHECK(s.mode == Mode::Typewriter && s.allowLeave && s.errors.empty());

        // Without settings lines: the defaults.
        s = ParseSettings("");
        CHECK(s.mode == Mode::None && !s.allowLeave && s.errors.empty());

        // A bad item_box value turns the box off, even after a good one.
        s = ParseSettings("item_box=typewriter\nitem_box=typewritter\n");
        CHECK(s.mode == Mode::None && s.errors.size() == 1);
        s = ParseSettings("item_box=typewriter\nitem_box=none\n");
        CHECK(s.mode == Mode::None && s.errors.empty());

        // allow_leave: 0/1 and the usual words; anything else is 0.
        for (const char* v : {"1", "true", "YES", "on"})
            CHECK(ParseSettings(std::string("allow_leave=") + v).allowLeave);
        for (const char* v : {"0", "false", "No", "off"})
        {
            s = ParseSettings(std::string("allow_leave=1\nallow_leave=") + v);
            CHECK(!s.allowLeave && s.errors.empty());
        }
        s = ParseSettings("allow_leave=1\nallow_leave=maybe\n");
        CHECK(!s.allowLeave && s.errors.size() == 1);
    }

    void TestIsSaveFile()
    {
        CHECK(IsSaveFile("data0.bin"));
        CHECK(IsSaveFile("DATA0.BIN"));
        CHECK(IsSaveFile("remote\\data0.bin"));
        CHECK(IsSaveFile("a/b/data0.bin"));
        CHECK(!IsSaveFile(nullptr));
        CHECK(!IsSaveFile(""));
        CHECK(!IsSaveFile("data1.bin"));
        CHECK(!IsSaveFile("data0.bin.bak"));
        CHECK(!IsSaveFile("xdata0.bin"));

        std::vector<uint8_t> data(kVanillaSaveSize);
        CHECK(IsVanillaSaveWrite("data0.bin", data.data(), static_cast<int64_t>(kVanillaSaveSize)));
        CHECK(!IsVanillaSaveWrite("other.bin", data.data(), static_cast<int64_t>(kVanillaSaveSize)));
        CHECK(!IsVanillaSaveWrite("data0.bin", data.data(), static_cast<int64_t>(kVanillaSaveSize) - 1));
        CHECK(!IsVanillaSaveWrite("data0.bin", nullptr, static_cast<int64_t>(kVanillaSaveSize)));
    }

    // The save hooks' decisions: what the game sees and what is written back, by mode and file.
    void TestSaveDecisions()
    {
        SaveBoxes boxes;
        boxes.slots[3] = {I(kGreenHerb, 2)};
        std::vector<uint8_t> ibox = WriteTail(boxes);
        std::vector<uint8_t> vanilla(kVanillaSaveSize, 0xAB);
        auto withTail = [&](const std::vector<uint8_t>& tail) {
            std::vector<uint8_t> f = vanilla;
            f.insert(f.end(), tail.begin(), tail.end());
            return f;
        };
        const std::vector<uint8_t> junk = {1, 2, 3, 4, 5};

        for (Mode mode : {Mode::None, Mode::Typewriter, Mode::Box})
        {
            bool box = mode != Mode::None;

            // No tail (a vanilla save, or a smaller file): nothing to keep; boxes are written with the box on.
            SaveBoxes s;
            s.trailing = {9};
            ReadOutcome r = ReadSave(mode, vanilla.data(), vanilla.size(), s);
            CHECK(r.gameSize == kVanillaSaveSize && r.result == ParseResult::NoBoxData);
            CHECK(r.tailMode == (box ? TailMode::Boxes : TailMode::Passthrough));
            CHECK(s.trailing.empty());
            CHECK(TailToWrite(r.tailMode, s).empty() == !box);
            r = ReadSave(mode, nullptr, 0, s);
            CHECK(r.gameSize == 0);

            // An IBOX block: read with the box on; kept byte for byte with it off.
            std::vector<uint8_t> f = withTail(ibox);
            r = ReadSave(mode, f.data(), f.size(), s);
            CHECK(r.gameSize == kVanillaSaveSize);
            if (box)
            {
                CHECK(r.result == ParseResult::Ok && r.tailMode == TailMode::Boxes);
                CHECK(s.slots[3] == boxes.slots[3]);
            }
            else
            {
                CHECK(r.tailMode == TailMode::Passthrough);
                CHECK(s.slots[3].empty());
            }
            CHECK(TailToWrite(r.tailMode, s) == ibox);

            // Something else after the vanilla data: always kept, never replaced by boxes.
            f = withTail(junk);
            r = ReadSave(mode, f.data(), f.size(), s);
            CHECK(r.gameSize == kVanillaSaveSize && r.tailMode == TailMode::Passthrough);
            if (box)
                CHECK(r.result == ParseResult::Invalid);
            CHECK(TailToWrite(r.tailMode, s) == junk);
        }
    }

    void TestDropInvalidItems()
    {
        std::vector<Item> items = {I(kGreenHerb), I(0), I(-1), I(kShotgun), F(), I(181), I(kFirstAid, -2), I(179)};
        CHECK(DropInvalidItems(items) == 4);
        CHECK(Ids(items) == (std::vector<int32_t>{kGreenHerb, kShotgun, kFiller, 179}));
        CHECK(DropInvalidItems(items) == 0);
    }

    // Scrolling and closing take a change the game made in the view, even without an organize pass.
    void TestScrollAndCloseSyncFirst()
    {
        ItemBox box;
        box.SetContents({I(kGreenHerb), I(kFirstAid), I(kInkRibbon), I(kHandgunAmmo), I(kGreenHerb), I(kFirstAid),
                         I(kInkRibbon), I(kHandgunAmmo)});
        box.Open();
        box.View().items[0] = I(kInkRibbon, 5); // the game swapped an item in, tidy
        CHECK(box.Scroll(1));
        CHECK(box.Slots()[0] == I(kInkRibbon, 5));

        box.View().items[1] = I(kHandgunAmmo, 7);
        box.Close();
        CHECK(box.Slots()[3] == I(kHandgunAmmo, 7));
    }

    void TestEmitter()
    {
        using namespace enhanced::x86;
        // Encodings, checked against the game's own instructions.
        uint8_t buf[64] = {};
        Emitter e(buf, sizeof(buf), 0x57AD69);
        e.MovMemImm(Edi, 0x10, 0x40000000);
        CHECK(Same(buf, {0xC7, 0x47, 0x10, 0x00, 0x00, 0x00, 0x40}));
        Emitter ef(buf, sizeof(buf), 0x57AC6E);
        ef.Pushfd();
        ef.Popfd();
        CHECK(Same(buf, {0x9C, 0x9D}));
        Emitter e2(buf, sizeof(buf), 0x5E3ECA);
        e2.MovMemReg(Edi, 0x2BC, Eax);
        CHECK(Same(buf, {0x89, 0x87, 0xBC, 0x02, 0x00, 0x00}));
        Emitter e3(buf, sizeof(buf), 0x5E3D01);
        e3.PushMem(Edi, 0x2BC);
        CHECK(Same(buf, {0xFF, 0xB7, 0xBC, 0x02, 0x00, 0x00}));
        Emitter e4(buf, sizeof(buf), 0x8B3757);
        e4.LeaEcxEsp(0x34);
        e4.PushEspDisp(0x20);
        e4.CmpEaxImm8(6);
        e4.Test(Eax);
        e4.AddEsp(0x3C);
        e4.Ret(4);
        CHECK(Same(buf, {0x8D, 0x4C, 0x24, 0x34, 0xFF, 0x74, 0x24, 0x20, 0x83, 0xF8, 0x06, 0x85, 0xC0, 0x83, 0xC4, 0x3C,
                         0xC2, 0x04, 0x00}));

        // Relative branches: the game's `call 0x6FA100` at 0x8B375B and `jl 0x5E510E` at 0x5E3BDA.
        Emitter call(buf, sizeof(buf), 0x8B375B);
        call.Call(0x6FA100);
        CHECK(Same(buf, {0xE8, 0xA0, 0x69, 0xE4, 0xFF}));
        Emitter jl(buf, sizeof(buf), 0x5E3BDA);
        jl.Jcc(Jl, 0x5E510E);
        CHECK(Same(buf, {0x0F, 0x8C, 0x2E, 0x15, 0x00, 0x00}));
        uint8_t site[8];
        CHECK(JccAt(site, 6, 0x5E3BDA, Jl, 0x5E510E) == 6);
        CHECK(Same(site, {0x0F, 0x8C, 0x2E, 0x15, 0x00, 0x00}));
        CHECK(BranchAt(site, 7, 0x8B3AA1, 0x8B3AA1 + 0x100, false) == 7);
        CHECK(Same(site, {0xE9, 0xFB, 0x00, 0x00, 0x00, 0x90, 0x90}));

        // [esp+disp] above 0x7F needs a disp32: a disp8 of 0x84 would be -0x7C.
        std::memset(buf, 0, sizeof(buf));
        Emitter big(buf, sizeof(buf), 0);
        big.LeaEcxEsp(0x7F);
        big.LeaEcxEsp(0x84);
        big.PushEspDisp(0x7F);
        big.PushEspDisp(0x84);
        CHECK(Same(buf, {0x8D, 0x4C, 0x24, 0x7F, 0x8D, 0x8C, 0x24, 0x84, 0x00, 0x00, 0x00, 0xFF, 0x74, 0x24, 0x7F,
                         0xFF, 0xB4, 0x24, 0x84, 0x00, 0x00, 0x00}));

        // Forward labels.
        Emitter f(buf, sizeof(buf), 0x1000);
        size_t label = f.JccForward(Jz);
        f.Ret();
        f.Bind(label);
        CHECK(Same(buf, {0x0F, 0x84, 0x01, 0x00, 0x00, 0x00, 0xC3}));

        // Overflow is reported, not written past the end.
        uint8_t small[4] = {};
        Emitter o(small, sizeof(small), 0);
        o.PushImm(1);
        CHECK(o.Overflowed());
    }

    // The box list (itembox_list.h).
    namespace list = enhanced::itemboxscreen;

    std::vector<int> RowSlots(const std::vector<list::Row>& rows)
    {
        std::vector<int> slots;
        for (const list::Row& r : rows)
            slots.push_back(r.slot);
        return slots;
    }

    // count one-slot items (green herbs) at slots 0..count-1.
    std::vector<Item> Herbs(int count)
    {
        return std::vector<Item>(static_cast<size_t>(count), I(kGreenHerb));
    }

    bool Turn(const std::vector<Item>& slots, int top, int cursor, int pages, int expectTop, int expectCursor)
    {
        list::PageTurn t{-1, -1};
        return list::TurnPage(list::RowsOf(slots, top, nullptr), top, cursor, pages, t) && t.top == expectTop &&
               t.cursor == expectCursor;
    }

    bool Stays(const std::vector<Item>& slots, int top, int cursor, int pages)
    {
        list::PageTurn t{-1, -1};
        return !list::TurnPage(list::RowsOf(slots, top, nullptr), top, cursor, pages, t);
    }

    void TestListRows()
    {
        // Fillers and empty slots are no rows; a row is the item's first slot.
        std::vector<Item> slots = {I(kShotgun), F(), I(kHandgunAmmo, 30), Item{}, I(kFirstAid)};
        auto rows = list::RowsOf(slots, 0, nullptr);
        CHECK((RowSlots(rows) == std::vector<int>{0, 2, 4}));
        CHECK(rows[1].id == kHandgunAmmo && rows[1].count == 30);

        // The view laid over its slots, past the end of the box too.
        Item view[kViewSlots] = {I(kInkRibbon, 2), Item{}, Item{}, I(kHookshot), F(), Item{}};
        rows = list::RowsOf(slots, 2, view);
        CHECK((RowSlots(rows) == std::vector<int>{0, 2, 5}));
        CHECK(rows[1].id == kInkRibbon && rows[2].id == kHookshot);
        // An untidy view: the hookshot at an odd slot (5) still takes its filler's slot (6).
        CHECK(list::HighlightRow(rows, 5) == 2);
        CHECK(list::HighlightRow(rows, 6) == 2);
        CHECK(list::HighlightRow(rows, 7) == 3); // the empty row
        CHECK(list::RowsOf({}, 0, nullptr).empty());

        // RowOfSlot: either slot of a two-slot item, a hole (the next item), after the last (the empty row).
        rows = list::RowsOf(slots, 0, nullptr);
        CHECK(list::RowOfSlot(rows, 0) == 0);
        CHECK(list::RowOfSlot(rows, 1) == 0);
        CHECK(list::RowOfSlot(rows, 3) == 2);
        CHECK(list::RowOfSlot(rows, 5) == 3);
        CHECK(list::RowOfSlot(rows, 12) == 3);
    }

    void TestTurnPage()
    {
        // An empty box: nowhere to go.
        CHECK(Stays({}, 0, 0, 1));
        CHECK(Stays({}, 0, 0, -1));

        // Ten items: a page down, then to the empty row after the last (the view can't go past the last
        // item's row), then no further; back up a page and to the first item.
        auto ten = Herbs(10);
        CHECK(Turn(ten, 0, 0, 1, 8, 0));
        CHECK(Turn(ten, 8, 0, 1, 8, 2));
        CHECK(Stays(ten, 8, 2, 1));
        CHECK(Turn(ten, 8, 2, -1, 2, 0));
        CHECK(Turn(ten, 0, 3, -1, 0, 0));
        CHECK(Stays(ten, 0, 0, -1));

        // A two-slot item last: the empty row is after its filler.
        auto twoSlotLast = Herbs(8);
        twoSlotLast.push_back(I(kShotgun));
        twoSlotLast.push_back(F());
        CHECK(Turn(twoSlotLast, 0, 0, 1, 8, 0));
        CHECK(Turn(twoSlotLast, 8, 0, 1, 8, 2));
        // The cursor on the filler is on the item.
        CHECK(Turn(twoSlotLast, 8, 1, 1, 8, 2));
        CHECK(Turn(twoSlotLast, 8, 1, -1, 0, 0));

        // The last item at an odd slot: the empty row is the next slot, in the same view row.
        auto nine = Herbs(9);
        CHECK(Turn(nine, 0, 0, 1, 8, 0));
        CHECK(Turn(nine, 8, 0, 1, 8, 1));

        // A two-slot item as the target: the view's top is its (even) slot.
        auto twoSlotTarget = Herbs(8);
        twoSlotTarget.insert(twoSlotTarget.end(), {I(kHookshot), F(), I(kGreenHerb), I(kGreenHerb)});
        CHECK(Turn(twoSlotTarget, 0, 0, 1, 8, 0));

        // Holes (MakeRoomForTwoSlot left two empty slots): the cursor on a hole counts as the next item.
        auto holes = Herbs(4);
        holes.insert(holes.end(), {Item{}, Item{}});
        for (int i = 0; i < 10; i++)
            holes.push_back(I(kGreenHerb));
        CHECK(Turn(holes, 4, 0, 1, 14, 0)); // row 4 (slot 6) + 8 = row 12, slot 14
        CHECK(Turn(holes, 4, 0, -1, 0, 0));
    }

    // The Box mode fallback thunk (EmitBoxSavePointMask): its bytes, and on 32-bit Windows a run of it
    // with the game's stack (the save point at [esp+0xB] on entry) that returns bl after the jmp back.
    void TestBoxSavePointMask()
    {
        using namespace enhanced::x86;
        uint8_t buf[32] = {};
        const uint32_t at = 0x10000000;
        Emitter e(buf, sizeof(buf), at);
        EmitBoxSavePointMask(e, 0x57AE07);
        CHECK(!e.Overflowed());
        const uint32_t rel = 0x57AE07u - (at + 13);
        CHECK(Same(buf, {0x53, 0x8A, 0x5C, 0x24, 0x0F, 0x80, 0xE3, 0x7F, 0xE9, static_cast<uint8_t>(rel),
                         static_cast<uint8_t>(rel >> 8), static_cast<uint8_t>(rel >> 16), static_cast<uint8_t>(rel >> 24)}));
        CHECK(e.Size() == 13);

#ifdef ITEMBOX_TEST_RUNS_X86
        auto code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        CHECK(code != nullptr);
        if (code == nullptr)
            return;
        const auto base = reinterpret_cast<uintptr_t>(code);
        // int __cdecl run(int savePoint): lay out the stack as the game has it, enter the thunk.
        Emitter run(code, 0x20, base);
        const uint8_t enter[] = {
            0x8B, 0x44, 0x24, 0x04, // mov eax, [esp+4]
            0x53,                   // push ebx
            0x83, 0xEC, 0x10,       // sub esp, 0x10
            0x88, 0x44, 0x24, 0x0B, // mov [esp+0xB], al
        };
        run.Bytes(enter, sizeof(enter));
        run.Jmp(base + 0x20);
        // The thunk, then "the game" at the jmp back: return bl, undo the thunk's push and the frame.
        Emitter thunk(code + 0x20, 0x20, base + 0x20);
        EmitBoxSavePointMask(thunk, base + 0x40);
        const uint8_t back[] = {
            0x0F, 0xB6, 0xC3, // movzx eax, bl
            0x5B,             // pop ebx (the thunk's push)
            0x83, 0xC4, 0x10, // add esp, 0x10
            0x5B,             // pop ebx
            0xC3,             // ret
        };
        std::memcpy(code + 0x40, back, sizeof(back));
        CHECK(!run.Overflowed() && !thunk.Overflowed());
        FlushInstructionCache(GetCurrentProcess(), code, 0x100);

        using Run = int(__cdecl*)(int);
        auto fn = reinterpret_cast<Run>(code);
        CHECK(fn(0x85) == 0x05);  // a box's save point: the room's typewriter id
        CHECK(fn(0x05) == 0x05);  // a typewriter's: unchanged
        CHECK(fn(0xFF) == 0x7F);
        CHECK(fn(0x100) == 0x00); // the byte only
        VirtualFree(code, 0, MEM_RELEASE);
#endif
    }

    void TestListHighlightAndKeys()
    {
        // Herbs at 0-3, a hole at 4-5 (MakeRoomForTwoSlot), a shotgun at 6-7, then nothing.
        auto slots = Herbs(4);
        slots.insert(slots.end(), {Item{}, Item{}, I(kShotgun), F()});
        auto rows = list::RowsOf(slots, 0, nullptr);
        CHECK(list::HighlightRow(rows, 2) == 2);
        CHECK(list::HighlightRow(rows, 4) == -1); // a hole: no row (the page is the next item's)
        CHECK(list::HighlightRow(rows, 5) == -1);
        CHECK(list::RowOfSlot(rows, 4) == 4);
        CHECK(list::HighlightRow(rows, 6) == 4);
        CHECK(list::HighlightRow(rows, 7) == 4); // the shotgun's filler
        CHECK(list::HighlightRow(rows, 8) == 5); // the empty row
        CHECK(list::HighlightRow(rows, 11) == 5);

        // Keys: up / down become the game's left / right, left / right turn a page, other bits stay.
        using list::kKeyDown;
        using list::kKeyLeft;
        using list::kKeyRight;
        using list::kKeyUp;
        const uint32_t other = 0x100;
        auto k = list::RemapListKeys(kKeyUp | other, rows, 2);
        CHECK(k.keys == (kKeyLeft | other) && k.pages == 0);
        k = list::RemapListKeys(kKeyDown | other, rows, 2);
        CHECK(k.keys == (kKeyRight | other) && k.pages == 0);
        k = list::RemapListKeys(kKeyLeft | other, rows, 2);
        CHECK(k.keys == other && k.pages == -1);
        k = list::RemapListKeys(kKeyRight, rows, 2);
        CHECK(k.keys == 0 && k.pages == 1);
        CHECK(list::RemapListKeys(other, rows, 2).keys == other);
        // Down stops at the empty row: from the shotgun it goes there, from there nowhere.
        CHECK(list::RemapListKeys(kKeyDown, rows, 6).keys == kKeyRight);
        k = list::RemapListKeys(kKeyDown, rows, 8);
        CHECK(k.keys == 0 && k.pages == 0);
        CHECK(list::RemapListKeys(kKeyUp, rows, 8).keys == kKeyLeft);
        // An empty box: the cursor is on the empty row.
        CHECK(list::RemapListKeys(kKeyDown, {}, 0).keys == 0);

        // A hole before the first item: no highlight, the page is the first item's, Down goes on.
        std::vector<Item> holeFirst = {Item{}, Item{}, I(kGreenHerb), I(kGreenHerb)};
        auto holeRows = list::RowsOf(holeFirst, 0, nullptr);
        CHECK(list::HighlightRow(holeRows, 0) == -1);
        CHECK(list::RowOfSlot(holeRows, 1) == 0);
        CHECK(list::RemapListKeys(kKeyDown, holeRows, 0).keys == kKeyRight);
        // Down from the hole in the middle goes on; from a hole after the last item (the empty row) not.
        CHECK(list::RemapListKeys(kKeyDown, rows, 4).keys == kKeyRight);
        auto holeLast = Herbs(2);
        holeLast.insert(holeLast.end(), {Item{}, Item{}});
        CHECK(list::RemapListKeys(kKeyDown, list::RowsOf(holeLast, 0, nullptr), 2).keys == 0);
    }

    bool Lines(const list::ListView& v, std::initializer_list<int> expected)
    {
        int i = 0;
        for (int e : expected)
            if (v.lines[i++] != e)
                return false;
        return true;
    }

    void TestListOf()
    {
        // Ten herbs: the box window at slot 6, the cursor on its 4th slot (slot 9, row 9): rows 7 and 8
        // above it, nothing below.
        auto ten = Herbs(10);
        auto rows = list::RowsOf(ten, 6, nullptr);
        auto v = list::ListOf(rows, 6, 3, true);
        CHECK(Lines(v, {7, 8, 9, -1, -1}) && v.band);
        // The focus elsewhere (the player's bag, a command list): the same lines, no band.
        v = list::ListOf(rows, 6, 3, false);
        CHECK(Lines(v, {7, 8, 9, -1, -1}) && !v.band);
        // No cursor: the window's first slot.
        v = list::ListOf(rows, 6, -1, true);
        CHECK(Lines(v, {4, 5, 6, 7, 8}) && !v.band);
        // The first item: blank lines above it.
        v = list::ListOf(rows, 0, 0, true);
        CHECK(Lines(v, {-1, -1, 0, 1, 2}));

        // The empty slot after the last item: a blank middle line under the last two items.
        v = list::ListOf(rows, 10, 0, true);
        CHECK(Lines(v, {8, 9, -1, -1, -1}) && v.band);
        CHECK(Lines(list::ListOf({}, 0, 0, true), {-1, -1, -1, -1, -1}));

        // A hole before the next item: a blank middle line, the item under it.
        auto holes = Herbs(4);
        holes.insert(holes.end(), {Item{}, Item{}, I(kGreenHerb), I(kGreenHerb)});
        rows = list::RowsOf(holes, 4, nullptr);
        v = list::ListOf(rows, 4, 0, true);
        CHECK(Lines(v, {2, 3, -1, 4, 5}));

        // A two-slot item: either of its slots shows it on the middle line.
        auto twoSlot = Herbs(2);
        twoSlot.insert(twoSlot.end(), {I(kShotgun), F(), I(kGreenHerb)});
        rows = list::RowsOf(twoSlot, 2, nullptr);
        CHECK(Lines(list::ListOf(rows, 2, 0, true), {0, 1, 2, 3, -1}));
        CHECK(Lines(list::ListOf(rows, 2, 1, true), {0, 1, 2, 3, -1}));
    }

    void TestListCounts()
    {
        CHECK(list::CountText(kHandgunAmmo, 30) == "30");
        CHECK(list::CountText(3, 0) == "0"); // an empty handgun
        CHECK(list::CountText(kInkRibbon, 1) == "1");
        CHECK(list::CountText(3, 0xFFFF) == "\xE2\x88\x9E");
        CHECK(list::CountText(40, 0xFFFF) == "\xE2\x88\x9E"); // infinite comes before the percentage
        // Sub-machinegun (11) and machinegun ammo (40): percent of 300, rounded up in single precision.
        CHECK(list::CountText(40, 300) == "100%");
        CHECK(list::CountText(11, 0) == "0%");
        CHECK(list::CountText(11, 1) == "1%");
        CHECK(list::CountText(40, 3) == "1%");
        CHECK(list::CountText(40, 150) == "50%");
        CHECK(list::CountText(40, 100) == "34%"); // 100 * (float)(1/300) * 100 is a little over 33.33
        CHECK(list::CountText(12, 300) == "100%"); // unused, but the game counts it in percent too
        // Single precision makes some whole percentages a little over, so the bag rounds them up: pinned
        // here, so a "fix" of the rounding doesn't drift from what the bag shows.
        CHECK(list::CountText(40, 39) == "14%");
        CHECK(list::CountText(11, 45) == "16%");
        // 0xRRGGBBAA (the game's count colours) to a message's 0xAABBGGRR.
        CHECK(list::RgbaToAbgr(0x87BC7AFF) == 0xFF7ABC87u);
        CHECK(list::RgbaToAbgr(0) == 0u);
    }

    void TestChooseMode()
    {
        // No item_box in any mod.ini: the Enhanced options.
        Choice c = ChooseMode(Mode::Typewriter, true, nullptr);
        CHECK(c.mode == Mode::Typewriter && c.allowLeave && c.note.empty());
        c = ChooseMode(Mode::None, false, nullptr);
        CHECK(c.mode == Mode::None && !c.allowLeave && c.note.empty());
        // A mod's boxes in the rooms, or its typewriter messages, win over the option; Leave stays the option's.
        const Mode box = Mode::Box, typewriter = Mode::Typewriter, none = Mode::None;
        c = ChooseMode(Mode::None, false, &box);
        CHECK(c.mode == Mode::Box && !c.allowLeave && !c.note.empty());
        c = ChooseMode(Mode::Typewriter, true, &box);
        CHECK(c.mode == Mode::Box && c.allowLeave);
        c = ChooseMode(Mode::None, false, &typewriter);
        CHECK(c.mode == Mode::Typewriter && !c.note.empty());
        // item_box=none decides nothing.
        c = ChooseMode(Mode::Typewriter, false, &none);
        CHECK(c.mode == Mode::Typewriter && !c.note.empty());
        c = ChooseMode(Mode::None, false, &none);
        CHECK(c.mode == Mode::None);
    }

    void TestTypewriterMessages()
    {
        // The game's eight text languages, each with its Use label; nothing else.
        for (const char* lang : {"eng", "fre", "ger", "ita", "spa", "jpn", "chS", "chT"})
            CHECK(FindTypewriterText(lang) != nullptr);
        CHECK(FindTypewriterText("rus") == nullptr);
        CHECK(FindTypewriterText("") == nullptr);
        CHECK(std::string(FindTypewriterText("ger")->hintAfter) == ": Kiste \xC3\xB6" "ffnen)");
        CHECK(std::string(FindTypewriterText("spa")->openQuestion) == "\xC2\xBF" "Abrir el ba\xC3\xBAl?");

        const TypewriterText& eng = *FindTypewriterText("eng");
        const std::string save = "\r\n<CNTR>There is a typewriter.<PAGE>\r\nRecord data?\r\n<SEL Yes_No>";
        std::string out;
        CHECK(PatchSaveQuestion(save, eng, out));
        CHECK(out == "\r\n<CNTR>There is a typewriter.<PAGE>\r\nRecord data? (<RGB 3CFF3C>Use</RGB>: open the item "
                     "box)\r\n<SEL Yes_No_Use>");
        CHECK(SaveQuestionHasUse(out));
        CHECK(!SaveQuestionHasUse(save));
        // Already patched (a mod's archive), or not the save question: left alone.
        const std::string patched = out;
        CHECK(!PatchSaveQuestion(patched, eng, out) && out.empty());
        CHECK(!PatchSaveQuestion("Record data?\r\n<SEL Yes_No>", eng, out)); // no <PAGE>
        CHECK(!PatchSaveQuestion("", eng, out));

        const TypewriterText& jpn = *FindTypewriterText("jpn");
        CHECK(PatchSaveQuestion("a<PAGE>\r\nb\r\n<SEL Yes_No>", jpn, out));
        CHECK(out == std::string("a<PAGE>\r\nb\xEF\xBC\x88<RGB 3CFF3C>\xE4\xBD\xBF\xE3\x81\x86</RGB>") + jpn.hintAfter +
                         "\r\n<SEL Yes_No_Use>");

        const std::string noRibbon = "\r\n<CNTR>There is a typewriter.<PAGE>\r\nIf you have an <RGB 3CFF3C>ink "
                                     "ribbon</RGB>,\r\nyou can save your data.";
        CHECK(PatchNoRibbon(noRibbon, eng, out));
        CHECK(out == noRibbon + "<PAGE>\r\nOpen the item box?\r\n<SEL Yes_No>");
        CHECK(NoRibbonAsks(out));
        CHECK(!NoRibbonAsks(noRibbon));
        const std::string asks = out;
        CHECK(!PatchNoRibbon(asks, eng, out)); // already asks
        CHECK(!PatchNoRibbon("If you have an ink ribbon, you can save your data.", eng, out)); // not green
    }
}

int main()
{
    TestTwoSlotIds();
    TestLayout();
    TestIsTidy();
    TestScroll();
    TestSyncFromView();
    TestSyncKeepsTwoSlotAligned();
    TestMakeRoomForTwoSlot();
    TestOpenCloseAndContents();
    TestSaveFormat();
    TestLoadedBoxIsOrganized();
    TestEmitter();
    TestBoxSavePointMask();
    TestSettings();
    TestIsSaveFile();
    TestSaveDecisions();
    TestDropInvalidItems();
    TestScrollAndCloseSyncFirst();
    TestListRows();
    TestTurnPage();
    TestListHighlightAndKeys();
    TestListOf();
    TestListCounts();
    TestChooseMode();
    TestTypewriterMessages();

    if (g_failures != 0)
    {
        std::fprintf(stderr, "itembox_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("itembox_test: all checks passed\n");
    return 0;
}
