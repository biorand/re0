// prog\game\pad\sGamePad.cpp

#include "game/pad/sGamePad.h"

namespace game::pad
{
    cPlayerPad* sGamePad::getPlayerPad(int ch) { return interop::call<0x600630, &sGamePad::getPlayerPad>(this, ch); }
}
