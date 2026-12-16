// prog\game\chara\enemy\uEnemy2c.cpp

#include "game/chara/enemy/uEnemy2c.h"

namespace game::chara
{
    void uEnemy2c::dispEffectAttack(uCharaBase* target, const float* pos, uint32_t kind, float scale) { interop::call<0x441890, &uEnemy2c::dispEffectAttack>(this, target, pos, kind, scale); }
    void uEnemy2c::dispEffectDamage(uint32_t weapon) { interop::call<0x441A60, &uEnemy2c::dispEffectDamage>(this, weapon); }
}