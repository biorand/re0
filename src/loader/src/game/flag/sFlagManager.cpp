// prog\game\flag\sFlagManager.cpp: the path is a guess (see the header).

#include "game/flag/sFlagManager.h"

namespace game::flag
{
    uint32_t sFlagManager::get(uint32_t id) { return interop::call<0x59B8D0, &sFlagManager::get>(this, id); }
}
