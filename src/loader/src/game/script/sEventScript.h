#pragma once

// prog\game\script\sEventScript.cpp: the path is a guess. The room scripts' manager.

#include "interop/interop.h"

#include <cstdint>

namespace game::script
{
    /// The room scripts: whether the room takes an item the inventory uses.
    class sEventScript
    {
    public:
        /// Whether room's scripts take item id as an event item (mode 3: the item is placed). Then nonzero (al).
        /// @address 0x57E9B0
        uint8_t checkItem2(uint32_t room, int id);

        /// Whether room's scripts have a use for item id (Use on a key item). Then nonzero (al).
        /// @address 0x57E9F0
        uint8_t checkItem3(uint32_t room, int id);

        /// Uses item id in room (starts its script). Nonzero (al) when it did.
        /// @address 0x57EA30
        uint8_t checkItem(uint32_t room, int id);

        /// The room scripts.
        /// @address 0xDCBEBC
        static inline sEventScript*& m_instance = interop::ref<sEventScript*>(0xDCBEBC);
    };
}
