// prog\game\chara\enemy\uEnemyBase.cpp

#include "game/chara/enemy/uEnemyBase.h"

namespace game
{
    void uEnemyBase::hitEffect(float* hitPos, int part, uint32_t weapon) { interop::call<0x4C8B80, &uEnemyBase::hitEffect>(this, hitPos, part, weapon); }
    bool uEnemyBase::targetStruggles(uCharaBase* target) { return interop::call<0x4C8ED0, &uEnemyBase::targetStruggles>(this, target); }
    float uEnemyBase::struggleWeight(uCharaBase* target) { return interop::call<0x4CAAE0, &uEnemyBase::struggleWeight>(this, target); }
}
