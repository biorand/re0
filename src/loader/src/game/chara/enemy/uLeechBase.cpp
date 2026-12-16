// prog\game\chara\enemy\uLeechBase.cpp

#include "game/chara/enemy/uLeechBase.h"

namespace game::chara
{
    void uLeechBase::dispEffectAttack(float scale) { interop::call<0x49BB00, &uLeechBase::dispEffectAttack>(this, scale); }
    void uLeechBase::dispEffectCrush() { interop::call<0x49BBD0, &uLeechBase::dispEffectCrush>(this); }
    void uLeechBase::dispEffectDamage(int32_t kind) { interop::call<0x49BDC0, &uLeechBase::dispEffectDamage>(this, kind); }
}