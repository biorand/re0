// prog\game\chara\enemy\uEnemy3a.cpp

#include "game/chara/enemy/uEnemy3a.h"

namespace game::chara
{
    void uEnemy3a::dispEffectDamage(int32_t kind, uCharaBase* attacker) { interop::call<0x485E00, &uEnemy3a::dispEffectDamage>(this, kind, attacker); }
}
