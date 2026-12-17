#pragma once

// ItemData (game::chara::ItemData in the Switch build): the folder is a guess, next to sItem.

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    /// An item and its amount, as sItemPut::CreateItem takes it.
    struct ItemData
    {
        int32_t mId;     ///< +0x00
        int32_t mAmount; ///< +0x04
    };
    static_assert(sizeof(ItemData) == 0x08);
}
