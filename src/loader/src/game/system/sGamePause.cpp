// prog\game\system\sGamePause.cpp: the path is a guess.

#include "game/system/sGamePause.h"
#include "interop/interop.h"

namespace game::pause
{
    void sGamePause::disableGamePause() { interop::call<0x600F10, &sGamePause::disableGamePause>(this); }
    void sGamePause::enableGamePause() { interop::call<0x600FF0, &sGamePause::enableGamePause>(this); }
    void sGamePause::forceDisableGamePause() { interop::call<0x601130, &sGamePause::forceDisableGamePause>(this); }
    bool sGamePause::isGamePause() { return interop::call<0x6014B0, &sGamePause::isGamePause>(this); }
    bool sGamePause::isPossibleGamePause() { return interop::call<0x6014D0, &sGamePause::isPossibleGamePause>(this); }
    void sGamePause::move() { interop::call<0x601610, &sGamePause::move>(this); }
}
