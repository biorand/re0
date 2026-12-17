#pragma once

// MT Framework's 4D vector (the exe has no path for MT; the file is ours).

#include <cstddef>

namespace mt
{
    /// A 4D vector (x, y, z and w): 16 bytes, aligned to 16. The GUI takes its positions as one of these.
    struct alignas(16) MtVector4
    {
        float x; ///< The x component.
        float y; ///< The y component.
        float z; ///< The z component.
        float w; ///< The w component.
    };
    static_assert(sizeof(MtVector4) == 0x10);
}
