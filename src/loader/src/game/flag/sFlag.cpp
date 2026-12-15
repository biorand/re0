// sFlag: the folder is a guess (see the header).

#include "game/flag/sFlag.h"

namespace game
{
    void sFlag::setFlag(uint32_t id, uint32_t value) { interop::call<0x59BD50, &sFlag::setFlag>(this, id, value); }

    uint8_t sFlag::setEnemyFlag(uint32_t id, uint32_t value) { return interop::call<0x59C320, &sFlag::setEnemyFlag>(this, id, value); }

    void sFlag::setFlagRaw(uint32_t id, uint32_t value) { interop::call<0x59CD20, &sFlag::setFlagRaw>(this, id, value); }
}
