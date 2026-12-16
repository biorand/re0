// prog\game\chara\enemy\monkey\uEnemy39.cpp

#include "game/chara/enemy/uEnemy39.h"

namespace game::chara::monkey
{
    void uEnemy39::__PlayHitSE(int32_t kind) { interop::call<0x47E060, &uEnemy39::__PlayHitSE>(this, kind); }
    void uEnemy39::__PutAttackEffect(uCharaBase* target, int32_t kind) { interop::call<0x47E2B0, &uEnemy39::__PutAttackEffect>(this, target, kind); }
    void uEnemy39::__PutSlaverEffect() { interop::call<0x47E900, &uEnemy39::__PutSlaverEffect>(this); }
}
