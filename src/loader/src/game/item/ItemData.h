#pragma once

// game::chara::ItemData (the Switch build's name): the folder is a guess, next to sItem.

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    /// An item and how many of it, as sItemPut::CreateItem takes it (a floor item's drop).
    struct ItemData
    {
        int32_t mId;     ///< +0x00, the item's id (game_id::ITEM_ID).
        int32_t mAmount; ///< +0x04, how many.
    };
    static_assert(sizeof(ItemData) == 0x08);
}
