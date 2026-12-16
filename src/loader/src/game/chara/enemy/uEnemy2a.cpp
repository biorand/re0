// prog\game\chara\enemy\uEnemy2a.cpp

#include "game/chara/enemy/uEnemy2a.h"

namespace game::chara
{
    void uEnemy2a::dispEffectAttack(uCharaBase* target, float* pos, uint32_t kind) { interop::call<0x4D4C70, &uEnemy2a::dispEffectAttack>(this, target, pos, kind); }
}
