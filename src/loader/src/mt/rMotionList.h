#pragma once

// mt\resource\rMotionList.cpp

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// A bank of motions (uCharaBase::mpMotionBanks): its header gives the count, which the script op 0x579A90 checks
    /// a motion's index against.
    class rMotionList
    {
    public:
        struct Header
        {
            uint8_t _00[0x06];
            uint16_t mCount; ///< +0x06
        };

        uint8_t _00[0x68];
        const Header* mpHeader; ///< +0x68
    };
    static_assert(offsetof(rMotionList::Header, mCount) == 0x06);
    static_assert(offsetof(rMotionList, mpHeader) == 0x68);
}
