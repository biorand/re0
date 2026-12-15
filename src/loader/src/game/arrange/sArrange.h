#pragma once

// prog\game\arrange\sArrange.cpp

#include "game/chara/uCharaBase.h"
#include "game/scene/SceneInfo.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::arrange
{
    /// The arrange: 1256 nodes holding every room's placed units (enemies, items, the players), in per-room lists
    /// and two free lists (see the Co-op and Enemy-Spawn-Format wiki pages; coop/room_sync.h reads the nodes as
    /// bytes).
    class sArrange
    {
    public:
        static constexpr int kNodeCount = 0x4E8;

        /// A node: the free-list link and its record (rArrangeEntry, from +0x08).
        struct Node
        {
            int32_t mNext; ///< +0x00, the next node of its list.
            uint8_t _04[0x0C - 0x04];
            int32_t mType; ///< +0x0C, the record's chara type.
            uint8_t _10[0x5C - 0x10];
        };

        /// A free node of room (from the room's free list), or -1.
        /// @address 0x40FB10
        int createUID(int room);

        /// The node of room's n-th enemy, or -1.
        /// @address 0x40FE40
        int getUID_AreaEnemyOffset(int room, int n);

        /// The node of room with type and id, or -1.
        /// @address 0x40FFC0
        int getUID_AreaType(uint32_t room, uint8_t type, uint8_t id);

        /// The nth node of room with type and id, or -1.
        /// @address 0x410070
        int getUID_AreaTypeOffset(uint32_t room, uint32_t type, uint32_t id, int nth);

        /// Spawns node slot's unit in scene, as room entry does (0x4109F0 passes sSpawnFlags).
        /// @address 0x410BB0
        chara::uCharaBase* loadCharRaw(scene::SceneInfo* scene, uint32_t slot, uint32_t flags);

        uint8_t _00[0x28];
        Node mNodes[kNodeCount]; ///< +0x28
        uint8_t _1C388[0x24FA4 - 0x1C388]; // +0x24CE8 the rooms' list heads
        int32_t mFreeLoc;      ///< +0x24FA4, the free list of the slots below 1000 (linked through Node::mNext).
        int32_t mFreeFix;      ///< +0x24FA8, the free list of the slots from 1000.
        int32_t mFirstDynamic; ///< +0x24FAC, the first dynamic slot (0x410130).

        /// loadCharRaw's third argument, as room entry passes it.
        /// @address 0xDCF2E4
        static inline uint32_t& sSpawnFlags = interop::ref<uint32_t>(0xDCF2E4);

        /// The arrange.
        /// @address 0xDCC010
        static inline sArrange*& m_instance = interop::ref<sArrange*>(0xDCC010);
    };
    static_assert(sizeof(sArrange::Node) == 0x5C);
    static_assert(offsetof(sArrange::Node, mType) == 0x0C);
    static_assert(offsetof(sArrange, mNodes) == 0x28);
    static_assert(offsetof(sArrange, mFreeLoc) == 0x24FA4);
    static_assert(offsetof(sArrange, mFreeFix) == 0x24FA8);
    static_assert(offsetof(sArrange, mFirstDynamic) == 0x24FAC);
}
