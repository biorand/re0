#pragma once

// prog\game\chara\sGameChara.cpp

#include "game/chara/uCharaBase.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game
{
    /// Creates, binds and deletes the character units (players, enemies, floor items) and keeps their resources.
    class sGameChara
    {
    public:
        /// A unit's entry: 90 of them from +0x20, so they end where the resource map starts. Co-op only reads the
        /// unit (at +0x2C + i * 0x10 from the object).
        struct Entry
        {
            uint8_t _00[0x0C];
            uCharaBase* mpUnit; ///< +0x0C, null when free.
        };

        /// Deletes unit.
        /// @address 0x51F460
        void deleteUnit(uCharaBase* unit);

        /// The unit of sArrange node slot, or null.
        /// @address 0x51FED0
        uCharaBase* unitOfSlot(int slot);

        uint8_t _00[0x20];
        Entry mUnits[0x5A]; ///< +0x20
        /// +0x5C0, the loaded chara resources by (type, id): an MSVC std::map's head node (+0x04 the root; a node
        /// has +0x00 left, +0x08 right, +0x0D isnil, +0x10 type, +0x14 id, +0x18 the resource).
        void* mpResourceMap;
        uint8_t _5C4[0x5C8 - 0x5C4];
        void** mpResourceDeps[2]; ///< +0x5C8, begin and end of the dependency resources (a std::vector).

        /// The character units.
        /// @address 0xDCC0D0
        static inline sGameChara*& instance = interop::ref<sGameChara*>(0xDCC0D0);
    };
    static_assert(sizeof(sGameChara::Entry) == 0x10);
    static_assert(offsetof(sGameChara, mUnits) == 0x20);
    static_assert(offsetof(sGameChara::Entry, mpUnit) == 0x0C);
    static_assert(offsetof(sGameChara, mpResourceMap) == 0x5C0);
    static_assert(offsetof(sGameChara, mpResourceDeps) == 0x5C8);
}
