#pragma once

// MT Framework's 3D vector (the exe has no path for MT; the file is ours).

#include <cstddef>

namespace mt
{
    /// A 3D vector. The fourth float, w, is padding: the functions that fill a vector set it to 0. 16 bytes, aligned
    /// to 16 (the exe moves them with movaps).
    struct alignas(16) MtVector3
    {
        float x; ///< The x component.
        float y; ///< The y component.
        float z; ///< The z component.
        float w; ///< The fourth float (0 when a function fills the vector).
    };
    static_assert(sizeof(MtVector3) == 0x10);
}
