// prog\game\chara\enemy\uEnemy31.cpp

#include "game/chara/enemy/uEnemy31.h"

namespace game::chara
{
    void uEnemy31::dispEffectAttack(uCharaBase* target, float* pos, uint32_t no, bool flag) { interop::call<0x4599C0, &uEnemy31::dispEffectAttack>(this, target, pos, no, flag); }
    void uEnemy31::dispEffectDamage(uint32_t weapon, int32_t part, bool first) { interop::call<0x459BD0, &uEnemy31::dispEffectDamage>(this, weapon, part, first); }
}