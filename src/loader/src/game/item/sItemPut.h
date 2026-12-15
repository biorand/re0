#pragma once

// sItemPut: the exe has no path for it; the folder is a guess, next to prog\game\item\rItemAngle.cpp.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    class uItem;

    /// The floor items of the current room: 28 slots of 0x24 at +0x20, the per-unit data of the live uItem units
    /// (see the Co-op wiki page, Floor items and pickups).
    class sItemPut
    {
    public:
        /// A floor item's data, 4 bytes into its slot. uItem::mpItem points to it.
        struct Item
        {
            uint32_t mFlags; ///< +0x00
            int32_t mId;     ///< +0x04, the item id.
            int32_t mAmount; ///< +0x08
        };

        /// Drops an item ({id, amount}) at pos, turned by rot: creates its uItem and takes a free sArrange node.
        /// What the inventory's drop (0x5E4B84) and the ItemPut op (0x581B53) call.
        /// @return the unit, or null.
        /// @address 0x4DE500
        uItem* CreateItem(int32_t* item, float* pos, float* rot);

        /// Picks item up: removes it from the scene, clears or frees its sArrange node, deletes the unit. The
        /// object (ecx) isn't used; the class is a guess.
        /// @address 0x4DE730
        void DeleteItem(uItem* item);

        /// The floor items.
        /// @address 0xDCE0A8
        static inline sItemPut*& m_instance = interop::ref<sItemPut*>(0xDCE0A8);
    };
    static_assert(offsetof(sItemPut::Item, mId) == 0x04);
    static_assert(offsetof(sItemPut::Item, mAmount) == 0x08);
}
