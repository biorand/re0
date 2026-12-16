// prog\game\pad\sGamePad.cpp

#include "game/pad/sGamePad.h"

namespace game::pad
{
    cPlayerPad* sGamePad::getPlayerPad(int ch) { return interop::call<0x600630, &sGamePad::getPlayerPad>(this, ch); }
    void sGamePad::setControlType(uint32_t ch, uint32_t type) { interop::call<0x600AB0, &sGamePad::setControlType>(this, ch, type); }
    void sGamePad::setKeyboardType(uint32_t type) { interop::call<0x600C50, &sGamePad::setKeyboardType>(this, type); }
}
