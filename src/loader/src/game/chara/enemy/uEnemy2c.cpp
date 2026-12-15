// prog\game\chara\enemy\uEnemy2c.cpp

#include "game/chara/enemy/uEnemy2c.h"

namespace game::chara
{
    void uEnemy2c::dispEffectDamage(uint32_t weapon) { interop::call<0x441A60, &uEnemy2c::dispEffectDamage>(this, weapon); }
}