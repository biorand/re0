// prog\game\flag\sFlagManager.cpp: the path is a guess (see the header).

#include "game/flag/sFlagManager.h"

namespace game::flag
{
    void sFlagManager::set(uint32_t id, uint32_t value) { interop::call<0x59BD50, &sFlagManager::set>(this, id, value); }

    uint8_t sFlagManager::setEnemyAsync(uint32_t id, uint32_t value) { return interop::call<0x59C320, &sFlagManager::setEnemyAsync>(this, id, value); }

    void sFlagManager::setWithoutCheck(uint32_t id, uint32_t value) { interop::call<0x59CD20, &sFlagManager::setWithoutCheck>(this, id, value); }
}
