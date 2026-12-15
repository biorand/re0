#pragma once

// sItem: the exe has no path for it; the folder is a guess, next to prog\game\item\rItemAngle.cpp.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game
{
    class uCharaBase;

    /// The players' bags (see the Co-op wiki page, Bags). The constructor is 0x4DC600.
    /// @address vtable 0xCC6D78
    class sItem
    {
    public:
        /// A character's bag (our name). Its functions are __thiscall on the bag.
        struct Bag
        {
            struct Slot
            {
                int32_t mId;     ///< +0x00, 0 empty, 180 the second half of a two-slot item.
                int32_t mAmount; ///< +0x04
            };

            /// Adds amount of item id.
            /// @return the slot, 7 for a file or a map (a flag only), -1 when full.
            /// @address 0x4DB4C0
            int addItem(int id, int amount);

            /// Moves ammo from the matching slots into the equipped weapon (the weapon think's reload, 0x505900).
            /// @return 1 when it reloaded.
            /// @address 0x4DB6B0
            uint32_t reload();

            /// Takes amount of item id out (a file or a map clears its flag).
            /// @return the slot, or -1.
            /// @address 0x4DB910
            int removeItem(int id, int amount);

            /// Takes n rounds from the equipped weapon (the weapon thinks' fire), unequipping it at 0.
            /// @return the rounds left.
            /// @address 0x4DB9C0
            uint32_t useAmmo(uCharaBase* unit, uint32_t n);

            int32_t mCharId;  ///< +0x00, 1 Rebecca, 5 Billy.
            Slot mSlots[7];   ///< +0x04, the grid (0..5) and the personal slot (6).
            int32_t mEquipped; ///< +0x3C, the equipped slot 0..5, or -1.
        };

        /// The weapon of item for character charId (0x4DD580 is what equipping maps it with).
        /// @return the weapon id, or -1.
        /// @address 0x4DD580
        int32_t weaponOf(int32_t charId, int32_t item);

        uint8_t _00[0x20];
        Bag mBags[2];      ///< +0x20, Rebecca's and Billy's.
        uint8_t mToggle[2]; ///< +0xA0, a byte per character (its meaning isn't known; 0x4DDE60 / 0x4DDF10).

        /// The bags.
        /// @address 0xDCBF44
        static inline sItem*& instance = interop::ref<sItem*>(0xDCBF44);
    };
    static_assert(sizeof(sItem::Bag) == 0x40);
    static_assert(offsetof(sItem::Bag, mSlots) == 0x04);
    static_assert(offsetof(sItem::Bag, mEquipped) == 0x3C);
    static_assert(offsetof(sItem, mBags) == 0x20);
    static_assert(offsetof(sItem, mToggle) == 0xA0);
}
