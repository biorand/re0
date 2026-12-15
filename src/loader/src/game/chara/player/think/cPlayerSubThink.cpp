// prog\game\chara\player\think\cPlayerSubThink.cpp

#include "game/chara/player/think/cPlayerSubThink.h"

namespace game::chara
{
    void cPlayerSubThink::updatePad(uPlayerBase* unit) { interop::call<0x4F7E30, &cPlayerSubThink::updatePad>(this, unit); }
}
