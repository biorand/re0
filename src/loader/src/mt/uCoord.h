#pragma once

// MT Framework's placed unit (the exe has no path for MT; the file is ours). Only what the inventory reads.

#include "interop/interop.h"
#include "mt/MtVector3.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// A unit with a place in the world: its position, rotation and scale (the game's characters derive from it,
    /// through uBaseModel, uModel and uGameModel).
    class uCoord
    {
    public:
        /// The rotation as Euler angles (from the quaternion at +0x50). The original returns the MtVector3 by value:
        /// out is its hidden return pointer (ret 4), and the function returns it.
        /// @address 0x719CC0
        MtVector3* getAngle(MtVector3* out) const;

        uint8_t _00[0x40];
        MtVector3 mPos; ///< +0x40, the position
    };
    static_assert(offsetof(uCoord, mPos) == 0x40);
}
