// prog\game\chara\player\sPlayer.cpp

#include "game/chara/player/sPlayer.h"

namespace game::chara
{
    uPlayerBase* sPlayer::getMain() { return interop::call<0x4EC780, &sPlayer::getMain>(this); }
}
