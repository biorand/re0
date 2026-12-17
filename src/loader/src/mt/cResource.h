#pragma once

// MT Framework's resources (cResource: a loaded file, reference counted; rTexture: a texture).

#include "interop/interop.h"

namespace mt
{
    /// A loaded resource, kept while something holds a reference to it.
    class cResource
    {
    public:
        /// Takes a reference.
        /// @address 0x71BE40
        void addRef();

        /// Lets go of a reference (the last one frees the resource).
        /// @address 0x71C1E0
        void release();
    };

    /// A texture resource (an item's icon, from sSubMenu::getItemTexture). Opaque here.
    class rTexture : public cResource
    {
    };
}
