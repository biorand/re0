#include "mt/cTimer.h"

#include "interop/interop.h"

namespace mt
{
    bool cTimer::update() { return interop::call<0x65E600, &cTimer::update>(this); }
}
