// prog\game\chara\enemy\hunter\uEnemy2f.cpp

#include "game/chara/enemy/uEnemy2f.h"

namespace game::chara::hunter
{
    void uEnemy2f::__PlayHitSE(int32_t kind) { interop::call<0x44ABC0, &uEnemy2f::__PlayHitSE>(this, kind); }
    void uEnemy2f::__PutAttackEffect(uCharaBase* target, int32_t kind) { interop::call<0x44BA50, &uEnemy2f::__PutAttackEffect>(this, target, kind); }
}
