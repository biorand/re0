// prog\game\chara\enemy\uEnemy10.cpp

#include "game/chara/enemy/uEnemy10.h"

namespace game::chara
{
    void uEnemy10::dispEffectDamage(uint32_t weapon) { interop::call<0x41CAC0, &uEnemy10::dispEffectDamage>(this, weapon); }
    void uEnemy10::effectBomb(uint32_t part, int32_t arg) { interop::call<0x4256A0, &uEnemy10::effectBomb>(this, part, arg); }
}