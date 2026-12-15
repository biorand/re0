// Debug only: logs what the game placed in the room being played, so a test can compare what a
// mod meant to place with the game, record by record. Called from the room hook (room.cpp) on the game
// thread, once per room, when enhanced-debug.ini is present.
//
// Sources (Jan 28 2025 build, see the Item Placement Format and Enemy Spawn Format wiki pages):
//  * sArrange (*0xDCC010): the placement table the game loaded from loctbl.arc. 1256 nodes of 0x5C
//    bytes at +0x28; per-room lists (sorted by slot) start at roomHeads[175] (+0x24CE8).
//    Node: +0x00 next slot, +0x04 room index, +0x08 rArrangeEntry { roomId, type, sub, enemyFlag,
//    actFlag, displayFlag, param/amount, state, pos[3], ... }.
//  * sGameChara (*0xDCC0D0): the live units. 90 entries of 0x10 bytes at +0x2C, unit pointer first.
//    A unit's sArrange slot is at unit+0xFF0 (0x526510), -1 when it was not spawned from the table.
//    sArrange::loadCharRaw (0x410BB0) uses the same list (0x51FED0) to skip records already spawned.
//  * uItem (record type 0x71, vtable 0xCC7CE0): +0x67A0 points 4 bytes into its sItemPut slot (*0xDCE0A8, 28 slots of
//    0x24 at +0x20). From there, +0x04 is the item id and +0x08 the amount the pickup gives (0x4E0180).
//  * uEnemy (record types 0x10..0x6F): state at +0x67C8 (0x4CC1E0).
//
// All reads are checked against the known sizes and done under SEH, so an unexpected game state
// is logged as an error instead of crashing the game.

#include "guard.h"
#include "loader.h"
#include "log.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    constexpr uintptr_t kArrange = 0xDCC010;   // sArrange*
    constexpr uintptr_t kGameChara = 0xDCC0D0; // sGameChara*
    constexpr uintptr_t kItemPut = 0xDCE0A8;   // sItemPut*

    constexpr int kArrangeSlots = 0x4E8;
    constexpr int kArrangeFixedSlots = 1000; // slots from here on hold arrange\locfix00 (fixed objects)
    constexpr size_t kArrangeNodes = 0x28;
    constexpr size_t kArrangeNodeSize = 0x5C;
    constexpr size_t kArrangeRoomHeads = 0x24CE8;
    constexpr int kArrangeRooms = 0xAF;

    constexpr size_t kGameCharaUnits = 0x2C;
    constexpr size_t kGameCharaUnitStride = 0x10;
    constexpr int kGameCharaUnitCount = 0x5A;

    constexpr size_t kUnitArrangeSlot = 0xFF0;
    constexpr uintptr_t kItemVtable = 0xCC7CE0; // uItem (uItem::ctor 0x4E0470)
    constexpr size_t kItemPutSlotPtr = 0x67A0;
    constexpr size_t kEnemyState = 0x67C8;

    constexpr size_t kItemPutSlots = 0x20;
    constexpr size_t kItemPutSlotSize = 0x24;
    constexpr int kItemPutSlotCount = 0x1C;
    constexpr size_t kItemPutSlotData = 4; // where uItem+0x67A0 points within a slot

    constexpr uint32_t kTypeItem = 0x71;

    // At most this many records and units are logged per room (the biggest Normal room has ~40).
    constexpr int kMaxRecords = 96;

    struct Record
    {
        int slot;
        int roomIndex;  // sArrange list the node is in
        int locRoom;    // rArrangeEntry.roomId (the .loc2 room id)
        int locIndex;   // index within that room's block of the table
        uint32_t type, sub, enemyFlag, actFlag, displayFlag, param, state;
        float pos[3];
        bool hasUnit;
        bool unitHasItem;
        bool unitHasState;
        uint32_t unitItem, unitAmount, unitState;
    };

    struct Snapshot
    {
        int listRooms[4];
        int listRoomCount;
        Record records[kMaxRecords];
        int recordCount;
        bool truncated;
        int units;         // live units in sGameChara
        int tableUnits;    // ... spawned from a table record
        int otherUnits;    // ... spawned from a record outside the logged lists
    };

    Snapshot s_snapshot;

    bool IsEnemyType(uint32_t type)
    {
        return type >= 0x10 && type <= 0x6F && type != 0x3B;
    }

    const uint8_t* Node(const uint8_t* arrange, int slot)
    {
        return arrange + kArrangeNodes + static_cast<size_t>(slot) * kArrangeNodeSize;
    }

    template <typename T>
    T At(const uint8_t* p, size_t offset)
    {
        T v;
        std::memcpy(&v, p + offset, sizeof(v));
        return v;
    }

    // Index of the record within its .loc2 room block: a table is copied into slots in file order
    // (sArrange::initTable 0x412110), so count the earlier slots of the same .loc2 room and table.
    int LocIndex(const uint8_t* arrange, int slot, int locRoom)
    {
        int index = 0;
        for (int s = slot >= kArrangeFixedSlots ? kArrangeFixedSlots : 0; s < slot; s++)
        {
            auto node = Node(arrange, s);
            if (At<int32_t>(node, 0x04) >= 0 && At<int32_t>(node, 0x08) == locRoom)
                index++;
        }
        return index;
    }

    void AddList(Snapshot& snap, int room)
    {
        if (room < 0 || room >= kArrangeRooms)
            return;
        for (int i = 0; i < snap.listRoomCount; i++)
        {
            if (snap.listRooms[i] == room)
                return;
        }
        if (snap.listRoomCount < static_cast<int>(sizeof(snap.listRooms) / sizeof(snap.listRooms[0])))
            snap.listRooms[snap.listRoomCount++] = room;
    }

    // Fills s_snapshot under enhanced::Guarded (no C++ objects with destructors in the guarded code: a
    // fault skips them). Returns false if the game structures are missing or a read faulted.
    bool TakeSnapshot(int room, char* error, size_t errorSize)
    {
        Snapshot& snap = s_snapshot;
        std::memset(&snap, 0, sizeof(snap));
        DWORD code = 0;
        auto result = enhanced::GuardedResult([&]
        {
            auto arrange = *reinterpret_cast<const uint8_t* const*>(kArrange);
            auto chara = *reinterpret_cast<const uint8_t* const*>(kGameChara);
            auto itemPut = *reinterpret_cast<const uint8_t* const*>(kItemPut);
            if (arrange == nullptr || chara == nullptr)
            {
                sprintf_s(error, errorSize, "no sArrange/sGameChara");
                return false;
            }

            // Live units and the table slots they came from.
            static int unitOfSlot[kArrangeSlots];
            for (int i = 0; i < kArrangeSlots; i++)
                unitOfSlot[i] = -1;
            const uint8_t* units[kGameCharaUnitCount] = {};
            AddList(snap, room);
            for (int u = 0; u < kGameCharaUnitCount; u++)
            {
                auto unit = At<const uint8_t*>(chara, kGameCharaUnits + u * kGameCharaUnitStride);
                if (unit == nullptr)
                    continue;
                units[u] = unit;
                snap.units++;
                int slot = At<int32_t>(unit, kUnitArrangeSlot);
                if (slot < 0 || slot >= kArrangeSlots)
                    continue;
                snap.tableUnits++;
                unitOfSlot[slot] = u;
                AddList(snap, At<int32_t>(Node(arrange, slot), 0x04));
            }

            // Records of the room's list, and of any other list a live unit came from (a room
            // variant can use its base room's records).
            for (int l = 0; l < snap.listRoomCount; l++)
            {
                int slot = At<int32_t>(arrange, kArrangeRoomHeads + snap.listRooms[l] * 4);
                for (int guard = 0; slot >= 0 && slot < kArrangeSlots && guard < kArrangeSlots; guard++)
                {
                    auto node = Node(arrange, slot);
                    if (snap.recordCount == kMaxRecords)
                    {
                        snap.truncated = true;
                        break;
                    }
                    Record& r = snap.records[snap.recordCount++];
                    r.slot = slot;
                    r.roomIndex = At<int32_t>(node, 0x04);
                    r.locRoom = At<int32_t>(node, 0x08);
                    r.locIndex = LocIndex(arrange, slot, r.locRoom);
                    r.type = At<uint32_t>(node, 0x0C);
                    r.sub = At<uint32_t>(node, 0x10);
                    r.enemyFlag = At<uint32_t>(node, 0x14);
                    r.actFlag = At<uint32_t>(node, 0x18);
                    r.displayFlag = At<uint32_t>(node, 0x1C);
                    r.param = At<uint32_t>(node, 0x20);
                    r.state = At<uint32_t>(node, 0x24);
                    std::memcpy(r.pos, node + 0x28, sizeof(r.pos));

                    int u = unitOfSlot[slot];
                    if (u >= 0)
                    {
                        auto unit = units[u];
                        r.hasUnit = true;
                        if (r.type == kTypeItem && itemPut != nullptr && At<uintptr_t>(unit, 0) == kItemVtable)
                        {
                            // Only follow the slot pointer if it points where it should into sItemPut's slots.
                            auto itemSlot = At<const uint8_t*>(unit, kItemPutSlotPtr);
                            auto first = itemPut + kItemPutSlots;
                            auto end = first + kItemPutSlotCount * kItemPutSlotSize;
                            if (itemSlot >= first && itemSlot < end &&
                                static_cast<size_t>(itemSlot - first) % kItemPutSlotSize == kItemPutSlotData)
                            {
                                r.unitHasItem = true;
                                r.unitItem = At<uint32_t>(itemSlot, 0x04);
                                r.unitAmount = At<uint32_t>(itemSlot, 0x08);
                            }
                        }
                        else if (IsEnemyType(r.type))
                        {
                            r.unitHasState = true;
                            r.unitState = At<uint32_t>(unit, kEnemyState);
                        }
                        unitOfSlot[slot] = -1;
                    }
                    slot = At<int32_t>(node, 0x00);
                }
            }
            for (int s = 0; s < kArrangeSlots; s++)
            {
                if (unitOfSlot[s] >= 0)
                    snap.otherUnits++;
            }
            return true;
        }, &code);
        if (!result)
        {
            sprintf_s(error, errorSize, "read fault 0x%08X", static_cast<unsigned>(code));
            return false;
        }
        return *result;
    }

    const char* Kind(uint32_t type)
    {
        if (type == 0)
            return "empty";
        if (type == kTypeItem)
            return "item";
        if (type == 0x70)
            return "object";
        if (type == 0x78)
            return "marker";
        if (IsEnemyType(type))
            return "enemy";
        return "other";
    }
}

namespace enhanced
{
    void LogRoomSpawns(int room)
    {
        char error[64] = {};
        if (!TakeSnapshot(room, error, sizeof(error)))
        {
            Log("spawn: error: %s; nothing logged", error);
            return;
        }
        const Snapshot& snap = s_snapshot;
        char code[16], loc[16];
        FormatRoomCode(room, code);
        Log("spawn: begin %s records=%d units=%d table_units=%d other_units=%d%s", code, snap.recordCount, snap.units,
            snap.tableUnits, snap.otherUnits, snap.truncated ? " truncated" : "");
        for (int i = 0; i < snap.recordCount; i++)
        {
            const Record& r = snap.records[i];
            FormatRoomCode(r.locRoom, loc);
            char live[96] = "unit=0";
            if (r.hasUnit && r.unitHasItem)
                sprintf_s(live, "unit=1 unit_item=%u unit_amount=%u", r.unitItem, r.unitAmount);
            else if (r.hasUnit && r.unitHasState)
                sprintf_s(live, "unit=1 unit_state=0x%02X", r.unitState);
            else if (r.hasUnit)
                sprintf_s(live, "unit=1");
            Log("spawn: rec %s/%d table=%s kind=%s slot=%d type=0x%02X sub=%u amount=%u state=0x%02X flag=%u act=%u "
                "disp=%u pos=%.0f,%.0f,%.0f %s",
                loc, r.locIndex, r.slot >= kArrangeFixedSlots ? "fix" : "loc", Kind(r.type), r.slot, r.type, r.sub, r.param,
                r.state, r.enemyFlag, r.actFlag, r.displayFlag, r.pos[0], r.pos[1], r.pos[2], live);
        }
        Log("spawn: end %s", code);
    }
}
