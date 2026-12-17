#pragma once

// prog\game\script\sEventScript.cpp: the path is a guess; the exe has no path for it.

#include "interop/interop.h"

#include <cstdint>

namespace game::script
{
    /// The room scripts' manager. The inventory asks it whether a room takes an item, and uses one.
    class sEventScript
    {
    public:
        /// Whether the scripts of room take item id as an event item (mode 3: the item is placed). Nonzero (al) when
        /// they do.
        /// @address 0x57E9B0
        uint8_t checkItem2(uint32_t room, int id);

        /// Whether the scripts of room have a use for item id (Use on a key item). Nonzero (al) when they do.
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
