// prog\game\chara\uCharaBase.cpp

#include "game/chara/uCharaBase.h"

namespace game::chara
{
    int uCharaBase::getExtraAtariNo(int type) const { return interop::call<0x522D80, &uCharaBase::getExtraAtariNo>(this, type); }
    scene::SceneInfo* uCharaBase::getScene() { return interop::call<0x526490, &uCharaBase::getScene>(this); }
}
