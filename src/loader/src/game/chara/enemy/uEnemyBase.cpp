// prog\game\chara\enemy\uEnemyBase.cpp

#include "game/chara/enemy/uEnemyBase.h"

namespace game::chara
{
    void uEnemyBase::deadCheck() { interop::call<0x4C81B0, &uEnemyBase::deadCheck>(this); }
    void uEnemyBase::enemyDispEffectDamage(float* hitPos, int part, uint32_t weapon) { interop::call<0x4C8B80, &uEnemyBase::enemyDispEffectDamage>(this, hitPos, part, weapon); }
    bool uEnemyBase::enemyLeverCheck(uCharaBase* target) { return interop::call<0x4C8ED0, &uEnemyBase::enemyLeverCheck>(this, target); }
    float uEnemyBase::getLeverCheckConutBias(uCharaBase* target) { return interop::call<0x4CAAE0, &uEnemyBase::getLeverCheckConutBias>(this, target); }
}
