// MT Framework's resources (see the header).

#include "mt/cResource.h"

namespace mt
{
    void cResource::addRef() { interop::call<0x71BE40, &cResource::addRef>(this); }
    void cResource::release() { interop::call<0x71C1E0, &cResource::release>(this); }
}
