// prog\game\door\sDoorLoad.cpp

#include "game/door/sDoorLoad.h"

namespace game
{
    bool sDoorLoad::motionDone() { return interop::call<0x551C70, &sDoorLoad::motionDone>(this); }

    void sDoorLoad::update() { interop::call<0x552300, &sDoorLoad::update>(this); }

    void sDoorLoad::changeRoom() { interop::call<0x552720, &sDoorLoad::changeRoom>(this); }
}
