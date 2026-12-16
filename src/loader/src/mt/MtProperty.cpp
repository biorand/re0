// MT Framework's properties (see the header).

#include "mt/MtProperty.h"

namespace mt
{
    bool MtProperty::getBool() const { return interop::call<0x6FBD60, &MtProperty::getBool>(this); }
    double MtProperty::getF64() const { return interop::call<0x6FD2C0, &MtProperty::getF64>(this); }
    int32_t MtProperty::getS32() const { return interop::call<0x6FD420, &MtProperty::getS32>(this); }
}
