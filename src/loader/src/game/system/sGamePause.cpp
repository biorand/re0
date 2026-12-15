// prog\game\system\sGamePause.cpp: the path is a guess.

#include "game/system/sGamePause.h"
#include "interop/interop.h"

namespace game::pause
{
    void sGamePause::enableGamePause() { interop::call<0x600FF0, &sGamePause::enableGamePause>(this); }
}
