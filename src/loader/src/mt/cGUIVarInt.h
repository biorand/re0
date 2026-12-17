#pragma once

// The path is a guess: an MT Framework GUI class.

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// A GUI variable (an int): a GUI's flows switch on it.
    class cGUIVarInt
    {
    public:
        uint8_t _00[0x10];
        int32_t mValue; ///< +0x10
    };
    static_assert(offsetof(cGUIVarInt, mValue) == 0x10);
}
