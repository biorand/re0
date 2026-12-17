// prog\game\chara\player\uPlayerBase.cpp

#include "game/chara/player/uPlayerBase.h"

namespace game::chara
{
    cPlayerThink* uPlayerBase::getThink() { return interop::call<0x533930, &uPlayerBase::getThink>(this); }
}
