// prog\game\system\sGamePause.cpp: the path is a guess.

#include "game/system/sGamePause.h"
#include "interop/interop.h"

namespace game::pause
{
    void sGamePause::disableGamePause() { interop::call<0x600F10, &sGamePause::disableGamePause>(this); }
    void sGamePause::enableGamePause() { interop::call<0x600FF0, &sGamePause::enableGamePause>(this); }
    bool sGamePause::isGamePause() { return interop::call<0x6014B0, &sGamePause::isGamePause>(this); }
}
