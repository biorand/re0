#pragma once

// mt\resource\rModel.cpp

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// A model resource.
    class rModel
    {
    public:
        uint8_t _00[0x50];
        uint32_t mState; ///< +0x50, 0x1 loaded.
    };
    static_assert(offsetof(rModel, mState) == 0x50);
}
