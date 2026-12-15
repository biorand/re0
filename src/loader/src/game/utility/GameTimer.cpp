// prog\game\utility\GameTimer.cpp

#include "game/utility/GameTimer.h"

#include "interop/interop.h"

namespace game::utility
{
    bool GameTimer::updateSecond() { return interop::call<0x65E600, &GameTimer::updateSecond>(this); }
}
