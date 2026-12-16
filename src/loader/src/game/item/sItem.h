#pragma once

// sItem: the exe has no path for it; the folder is a guess, next to prog\game\item\rItemAngle.cpp.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    class uCharaBase;
    class uPlayerBase;

    /// A character's bag (sItem holds Rebecca's and Billy's).
    class cBaggage
    {
    public:
        struct Slot
        {
            int32_t mId;     ///< +0x00, 0 empty, 180 the second half of a two-slot item.
            int32_t mAmount; ///< +0x04
        };

        /// The inventory's Equip (applyPlayerStatus 0x5D7720 wears what it returns): slot becomes the equipped one if
        /// its item is a weapon of this character; -1 unequips.
        /// @return the weapon id to wear (0 for slot -1), or -1 when the slot's item isn't a weapon (nothing changes).
        /// @address 0x4DB2F0
        int32_t EquipWeapon(int32_t slot);

        /// Adds amount of item id.
        /// @return the slot, 7 for a file or a map (a flag only), -1 when full.
        /// @address 0x4DB4C0
        int GetItem(int id, int amount);

        /// Moves ammo from the matching slots into the equipped weapon (the weapon think's reload, 0x505900).
        /// @return 1 when it reloaded.
        /// @address 0x4DB6B0
        uint32_t ReloadBullet();

        /// Takes amount of item id out (a file or a map clears its flag).
        /// @return the slot, or -1.
        /// @address 0x4DB910
        int SubItem(int id, int amount);

        /// Takes n rounds from the equipped weapon (the weapon thinks' fire), unequipping it at 0.
        /// @return the rounds left.
        /// @address 0x4DB9C0
        uint32_t UseBulletNum(uCharaBase* unit, uint32_t n);

        /// Uses recovery item id (42..53, 136) on player: its life up by the item's amount to the character's maximum
        /// (tables 0xCC697C), its poison off for a curing one (0xCC69AC). 0x33, the Green+Red+Blue mix, heals fully and
        /// cures; 0x35, the First-Aid Spray, heals fully only. The bag itself isn't read or changed.
        /// @return 1 when the item does anything.
        /// @address 0x4DBBE0
        uint8_t UseRecoveryItem(uPlayerBase* player, int32_t id);

        int32_t mCharId;  ///< +0x00, 1 Rebecca, 5 Billy.
        Slot mSlots[7];   ///< +0x04, the grid (0..5) and the personal slot (6).
        int32_t mEquipped; ///< +0x3C, the equipped slot 0..5, or -1.
    };
    static_assert(sizeof(cBaggage) == 0x40);
    static_assert(offsetof(cBaggage, mSlots) == 0x04);
    static_assert(offsetof(cBaggage, mEquipped) == 0x3C);

    /// The players' bags (see the Co-op wiki page, Bags). The constructor is 0x4DC600.
    /// @address vtable 0xCC6D78
    class sItem
    {
    public:
        /// Exchanges two grid slots (the main player's and the partner's).
        /// @address 0x4DDFC0
        void trade(int mainSlot, int partnerSlot);

        /// The weapon of item for character charId (0x4DD580 is what equipping maps it with).
        /// @return the weapon id, or -1.
        /// @address 0x4DD580
        int32_t ItemtoWeapon(int32_t charId, int32_t item);

        /// The bag of a player unit's chara id (uCharaBase::getCharaID).
        /// @address 0x4DC8B0
        cBaggage* GetCharBag(int32_t charaId);

        uint8_t _00[0x20];
        cBaggage mBags[2];      ///< +0x20, Rebecca's and Billy's.
        uint8_t mToggle[2]; ///< +0xA0, a byte per character (its meaning isn't known; 0x4DDE60 / 0x4DDF10).

        /// The bags.
        /// @address 0xDCBF44
        static inline sItem*& m_instance = interop::ref<sItem*>(0xDCBF44);
    };
    static_assert(offsetof(sItem, mBags) == 0x20);
    static_assert(offsetof(sItem, mToggle) == 0xA0);
}
