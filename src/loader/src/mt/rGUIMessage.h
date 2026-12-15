#pragma once

// An MT Framework GUI resource.

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// A message group's resource: its texts by id.
    class rGUIMessage
    {
    public:
        uint8_t _00[0x88];
        uint32_t mCount; ///< +0x88
        uint8_t _8C[0x98 - 0x8C];
        const char** mpTexts; ///< +0x98
    };
    static_assert(offsetof(rGUIMessage, mCount) == 0x88);
    static_assert(offsetof(rGUIMessage, mpTexts) == 0x98);
}
