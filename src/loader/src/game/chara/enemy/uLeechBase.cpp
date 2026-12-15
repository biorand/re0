// prog\game\chara\enemy\uLeechBase.cpp

#include "game/chara/enemy/uLeechBase.h"

namespace game::chara
{
    void uLeechBase::dispEffectDamage(int32_t kind) { interop::call<0x49BDC0, &uLeechBase::dispEffectDamage>(this, kind); }
}