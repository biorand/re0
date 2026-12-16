// prog\game\game_info\sGameInfo.cpp: the path is a guess (see the header).

#include "game/game_info/sGameInfo.h"

namespace game::game_info
{
    GameState* sGameInfo::getGameState() { return interop::call<0x59CF40, &sGameInfo::getGameState>(this); }

    void sGameInfo::setWeskerMode(bool flag) { interop::call<0x59D530, &sGameInfo::setWeskerMode>(this, flag); }

    uint32_t* sGameInfo::getGameState2() { return interop::call<0xA885B0, &sGameInfo::getGameState2>(this); }

    void sGameInfo::setGameStartMode(int mode) { interop::call<0xA891F0, &sGameInfo::setGameStartMode>(this, mode); }
}
