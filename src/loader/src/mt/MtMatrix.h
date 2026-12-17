#pragma once

// MT Framework's 4x4 matrix (the exe has no path for MT; the file is ours).

#include "interop/interop.h"
#include "mt/MtVector3.h"

#include <cstddef>

namespace mt
{
    /// Row-major, the translation in row 3 (m[3][0..2]).
    struct alignas(16) MtMatrix
    {
        /// The rotation as Euler angles in ZXY order. The original returns the MtVector3 by value: out is its hidden
        /// return pointer (ret 4), and the function returns it.
        /// @address 0x67FCC0
        MtVector3* eulerAngleZXY(MtVector3* out) const;

        /// Multiplies this matrix by the rotation rot (Euler angles, XYZ) and the translation trans.
        /// @address 0x67FEF0
        void mulRotTransXYZ(const MtVector3& rot, const MtVector3& trans);

        float m[4][4]; ///< The matrix, m[row][column]: 64 bytes, no other fields.

        /// The identity.
        /// @address 0xDC1EA0
        static inline const MtMatrix& Identity = interop::ref<const MtMatrix>(0xDC1EA0);
    };
    static_assert(sizeof(MtMatrix) == 0x40);
}
