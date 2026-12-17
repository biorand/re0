#pragma once

// MT Framework's 3D vector (the exe has no path for MT; the file is ours).

#include <cstddef>

namespace mt
{
    /// x, y, z and a fourth float the functions that fill one set to 0: 16 bytes, aligned to 16 (the exe moves them
    /// with movaps).
    struct alignas(16) MtVector3
    {
        float x;
        float y;
        float z;
        float w;
    };
    static_assert(sizeof(MtVector3) == 0x10);
}
