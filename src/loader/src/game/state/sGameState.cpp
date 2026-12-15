// sGameState: the folder is a guess (see the header).

#include "game/state/sGameState.h"

namespace game
{
    void sGameState::restore(bool flag) { interop::call<0x59D530, &sGameState::restore>(this, flag); }

    uint32_t* sGameState::flags() { return interop::call<0xA885B0, &sGameState::flags>(this); }

    void sGameState::setMode(int mode) { interop::call<0xA891F0, &sGameState::setMode>(this, mode); }
}
