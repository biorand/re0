// prog\game\chara\enemy\uEnemy34.cpp

#include "game/chara/enemy/uEnemy34.h"

namespace game::chara
{
    void uEnemy34::putAttackEffect(uCharaBase* target) { interop::call<0x462C70, &uEnemy34::putAttackEffect>(this, target); }
    void uEnemy34::putDamageEffect() { interop::call<0x462F60, &uEnemy34::putDamageEffect>(this); }
}