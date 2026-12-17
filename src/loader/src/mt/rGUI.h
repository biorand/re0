#pragma once

// MT Framework's GUI resource (rGUI: a GUI file's instances, objects and texture table).

#include "interop/interop.h"

#include <cstdint>

namespace mt
{
    class rTexture;

    /// A GUI file. Its texture table gives each texture id the texture its objects draw; the inventory swaps an item's
    /// icon into a slot's id.
    class rGUI
    {
    public:
        /// Gives texture id the texture texture (the caller has taken a reference to it).
        /// @return the texture it had, whose reference the caller lets go; nullptr if none (or no such id).
        /// @address 0x885D40
        rTexture* replaceTexture(uint32_t id, rTexture* texture);
    };
}
