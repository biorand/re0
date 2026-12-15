// prog\game\chara\enemy\uEnemy47.cpp

#include "game/chara/enemy/uEnemy47.h"

namespace game::chara
{
    void uEnemy47::animSetSub(uint32_t layer, uint32_t motion, uint32_t flags, float interp, uint32_t a5) { interop::call<0x4C05F0, &uEnemy47::animSetSub>(this, layer, motion, flags, interp, a5); }

    uint32_t uEnemy47::checkObjAtari(void* player, float* pos, float radius) { return interop::call<0x4C0C80, &uEnemy47::checkObjAtari>(this, player, pos, radius); }

    void uEnemy47::onUpdate() { interop::call<0x4C21E0, &uEnemy47::onUpdate>(this); }

    void uEnemy47::spitMachine() { interop::call<0x4C2D20, &uEnemy47::spitMachine>(this); }
}
