// prog\game\door\sDoorLoad.cpp

#include "game/door/sDoorLoad.h"

namespace game::door
{
    bool sDoorLoad::isDoorMotionEnd() { return interop::call<0x551C70, &sDoorLoad::isDoorMotionEnd>(this); }

    void sDoorLoad::move() { interop::call<0x552300, &sDoorLoad::move>(this); }

    void sDoorLoad::moveNextArea() { interop::call<0x552720, &sDoorLoad::moveNextArea>(this); }
}
