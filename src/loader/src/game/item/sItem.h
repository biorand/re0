#pragma once

// sItem: the exe has no path for it; the folder is a guess, next to prog\game\item\rItemAngle.cpp.

#include "game/item/cBaggage.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    /// The players' bags and the item tables. The constructor is 0x4DC600.
    /// @address vtable 0xCC6D78
    class sItem
    {
    public:
        /// Compacts the bags (what the inventory's divide does after it stored both slots).
        /// @address 0x4DC710
        void BagFill();

        /// How many slots item id takes: 1, or 2 for a two-slot item.
        /// @address 0x4DC820
        int GetBlock(int id);

        /// The controlled character's bag.
        /// @address 0x4DC8E0
        cBaggage* GetMainBag();

        /// The partner's bag, or null without a partner.
        /// @address 0x4DCA00
        cBaggage* GetSubBag();

        /// Whether item id can be put down (dropped).
        /// @address 0x4DCA70
        bool IsLayDown(int id);

        /// Whether item id can be put down in area (an event's place for an item: areas 8, 0x11, 0x6B, 0x70, 0x98, 0x9E).
        /// @address 0x4DCAC0
        bool IsLayDownEvent(uint32_t area, int id);

        /// How high item id lies above the floor when dropped. Returns in st0.
        /// @address 0x4DCB20
        float Item2LeaveHeight(int id);

        /// Item id's row in the divide table (uGUISubMenu::saDivideTable).
        /// @address 0x4DD470
        int ItemtoDivSrc(int id);

        /// Whether a character carries the suitcase (its personal item opens the costume change): main true asks
        /// it of the controlled character, false of the partner. Reads that character's mSuitCase byte.
        /// @return the byte (al), 0 without the character.
        /// @address 0x4DDD20
        uint8_t isSuitCase(bool main);

        /// Exchanges two slots (the controlled character's and the partner's).
        /// @address 0x4DDFC0
        void trade(int mainSlot, int subSlot);

        uint8_t _00[0x20];
        cBaggage mBags[2];   ///< +0x20, Rebecca's and Billy's
        uint8_t mSuitCase[2]; ///< +0xA0, a byte per character (isSuitCase, setSuitCase 0x4DDE60)

        /// The bags.
        /// @address 0xDCBF44
        static inline sItem*& m_instance = interop::ref<sItem*>(0xDCBF44);
    };
    static_assert(offsetof(sItem, mBags) == 0x20);
    static_assert(offsetof(sItem, mSuitCase) == 0xA0);
}
