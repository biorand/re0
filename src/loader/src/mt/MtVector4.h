#pragma once

// MT Framework's 4D vector (the exe has no path for MT; the file is ours).

#include <cstddef>

namespace mt
{
    /// x, y, z, w: 16 bytes, aligned to 16.
    struct alignas(16) MtVector4
    {
        float x;
        float y;
        float z;
        float w;
    };
    static_assert(sizeof(MtVector4) == 0x10);
}
