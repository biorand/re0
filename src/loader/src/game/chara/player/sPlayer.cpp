// prog\game\chara\player\sPlayer.cpp

#include "game/chara/player/sPlayer.h"

namespace game
{
    void sPlayer::swapPlayer(int mode) { interop::call<0x4ECC30, &sPlayer::swapPlayer>(this, mode); }

    void sPlayer::refresh() { interop::call<0x4ECCF0, &sPlayer::refresh>(this); }

    void sPlayer::setTeamMode(uint8_t follow) { interop::call<0x4ECDF0, &sPlayer::setTeamMode>(this, follow); }

    uPlayerBase* sPlayer::getPartner() { return interop::call<0x96CD30, &sPlayer::getPartner>(this); }
}
