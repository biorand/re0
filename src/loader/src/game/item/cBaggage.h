#pragma once

// cBaggage: the exe has no path for it; the folder is a guess, next to prog\game\item\rItemAngle.cpp (sItem holds the
// bags).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    class uPlayerBase;

    /// A character's bag (sItem holds Rebecca's and Billy's): 6 slots, the personal item and the equipped slot.
    class cBaggage
    {
    public:
        /// The slots, not counting the personal item.
        static constexpr int kSlots = 6;

        /// A slot. Its tsl::array accessors (0x4DD610 the slot, 0x4DD640 its id, 0x4DD670 its amount, 0x4DDE20 a
        /// store) assert that the index is under kSlots.
        struct Slot
        {
            int32_t mId;     ///< +0x00, 0 empty, 0xB4 the second half of a two-slot item.
            int32_t mAmount; ///< +0x04, 0xFFFF infinite.
        };

        /// Puts item id with amount into slot (6 the personal item).
        /// @address 0x4DAF30
        void ChangeItem(int slot, int id, uint32_t amount);

        /// Empties slot (both halves of a two-slot item).
        /// @address 0x4DB270
        void DelItem(int slot);

        /// The inventory's Equip: slot becomes the equipped one if its item is a weapon of this character. -1
        /// unequips.
        /// @return the weapon id to wear (0 for slot -1), or -1 when the slot's item isn't a weapon.
        /// @address 0x4DB2F0
        int32_t EquipWeapon(int32_t slot);

        /// How many of the bag's slots are free (empty).
        /// @address 0x4DB480
        int GetFreeNum();

        /// Adds amount of item id to the bag.
        /// @return the slot, 10 when it went onto a weapon's ammo, 7 for a file or a map (a flag only), -1 when full.
        /// @address 0x4DB4C0
        int GetItem(int id, uint32_t amount);

        /// Uses recovery item id (42..53, 136) on player. The bag itself isn't read or changed.
        /// @return 1 (al) when the item does anything.
        /// @address 0x4DBBE0
        uint8_t UseRecoveryItem(uPlayerBase* player, int32_t id);

        /// The amount the inventory shows for slot's item: 0xFFFF for an infinite weapon.
        /// @address 0x4DC290
        uint32_t getItemNumForUI(uint32_t slot);

        int32_t mCharId;        ///< +0x00, 1 Rebecca, 5 Billy.
        Slot mSlots[kSlots];    ///< +0x04, the six slots.
        Slot mPersonal;         ///< +0x34, the personal item (slot 6).
        int32_t mEquipped;      ///< +0x3C, the equipped slot 0..5, or -1.
    };
    static_assert(sizeof(cBaggage) == 0x40);
    static_assert(offsetof(cBaggage, mSlots) == 0x04);
    static_assert(offsetof(cBaggage, mPersonal) == 0x34);
    static_assert(offsetof(cBaggage, mEquipped) == 0x3C);
}
