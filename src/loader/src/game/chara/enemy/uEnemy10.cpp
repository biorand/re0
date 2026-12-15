// prog\game\chara\enemy\uEnemy10.cpp

#include "game/chara/enemy/uEnemy10.h"

namespace game::chara
{
    void uEnemy10::dispEffectDamage(uint32_t weapon) { interop::call<0x41CAC0, &uEnemy10::dispEffectDamage>(this, weapon); }
}