// An MT Framework GUI variable (see cGUIVarInt.h).

#include "mt/cGUIVarInt.h"

namespace mt
{
    void cGUIVarInt::set(int value, bool force) { interop::call<0x881860, &cGUIVarInt::set>(this, value, force); }
}
