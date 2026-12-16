// prog\game\chara\enemy\uEnemy43.cpp

#include "game/chara/enemy/uEnemy43.h"

namespace game::chara
{
    uEnemyBase* uEnemy43::createLeech02(uCharaBase* parent, const float* matrix) { return interop::call<0x4A7110, &uEnemy43::createLeech02>(parent, matrix); }
    void uEnemy43::dispEffectAttack(uCharaBase* target, const float* pos, uint32_t kind, float scale) { interop::call<0x4A78D0, &uEnemy43::dispEffectAttack>(this, target, pos, kind, scale); }
    void uEnemy43::dispEffectDamage(int32_t kind) { interop::call<0x4A7AB0, &uEnemy43::dispEffectDamage>(this, kind); }
}
