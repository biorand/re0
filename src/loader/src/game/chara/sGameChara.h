#pragma once

// prog\game\chara\sGameChara.cpp

#include "game/chara/cCharaResource.h"
#include "game/chara/uCharaBase.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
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

        /// A node of the resource map (an MSVC std::map<(type, id), cCharaResource*>).
        struct ResourceNode
        {
            ResourceNode* mpLeft;   ///< +0x00
            ResourceNode* mpParent; ///< +0x04, the head's is the root.
            ResourceNode* mpRight;  ///< +0x08
            uint8_t mColor;         ///< +0x0C
            uint8_t mIsNil;         ///< +0x0D, the head.
            uint8_t _0E[2];
            int32_t mType;                ///< +0x10
            uint32_t mId;                 ///< +0x14
            cCharaResource* mpResource;   ///< +0x18, null for a dependency's key.
        };

        /// Deletes unit.
        /// @address 0x51F460
        void charDelete(uCharaBase* unit);

        /// The unit of sArrange node slot, or null.
        /// @address 0x51FED0
        uCharaBase* getInfoUID(int slot);

        uint8_t _00[0x20];
        Entry mUnits[0x5A]; ///< +0x20
        ResourceNode* mpResourceMap; ///< +0x5C0, the loaded chara resources by (type, id): the map's head node.
        uint8_t _5C4[0x5C8 - 0x5C4];
        cCharaResource** mpResourceDeps[2]; ///< +0x5C8, begin and end of the dependency resources (a std::vector).

        /// The character units.
        /// @address 0xDCC0D0
        static inline sGameChara*& m_instance = interop::ref<sGameChara*>(0xDCC0D0);
    };
    static_assert(sizeof(sGameChara::Entry) == 0x10);
    static_assert(offsetof(sGameChara, mUnits) == 0x20);
    static_assert(offsetof(sGameChara::Entry, mpUnit) == 0x0C);
    static_assert(offsetof(sGameChara::ResourceNode, mIsNil) == 0x0D);
    static_assert(offsetof(sGameChara::ResourceNode, mType) == 0x10);
    static_assert(offsetof(sGameChara::ResourceNode, mpResource) == 0x18);
    static_assert(offsetof(sGameChara, mpResourceMap) == 0x5C0);
    static_assert(offsetof(sGameChara, mpResourceDeps) == 0x5C8);
}
