// MT Framework's 4x4 matrix (see the header).

#include "mt/MtMatrix.h"

namespace mt
{
    MtVector3* MtMatrix::eulerAngleZXY(MtVector3* out) const { return interop::call<0x67FCC0, &MtMatrix::eulerAngleZXY>(this, out); }
    void MtMatrix::mulRotTransXYZ(const MtVector3& rot, const MtVector3& trans) { interop::call<0x67FEF0, &MtMatrix::mulRotTransXYZ>(this, rot, trans); }
}
