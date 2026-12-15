// prog\game\chara\player\sPlayer.cpp

#include "game/chara/player/sPlayer.h"

namespace game::chara
{
    void sPlayer::playerChange(int mode) { interop::call<0x4ECC30, &sPlayer::playerChange>(this, mode); }

    void sPlayer::resetAfterChg() { interop::call<0x4ECCF0, &sPlayer::resetAfterChg>(this); }

    void sPlayer::setPlayerTrace(uint8_t follow) { interop::call<0x4ECDF0, &sPlayer::setPlayerTrace>(this, follow); }

    uPlayerBase* sPlayer::getSub() { return interop::call<0x96CD30, &sPlayer::getSub>(this); }
}
