// MT Framework's placed unit (see the header).

#include "mt/uCoord.h"

namespace mt
{
    MtVector3* uCoord::getAngle(MtVector3* out) const { return interop::call<0x719CC0, &uCoord::getAngle>(this, out); }
}
