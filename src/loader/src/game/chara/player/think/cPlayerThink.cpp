// prog\game\chara\player\think\cPlayerThink.cpp

#include "game/chara/player/think/cPlayerThink.h"

namespace game
{
    void cPlayerThink::subThink(uPlayerBase* unit) { interop::call<0x4F7E30, &cPlayerThink::subThink>(this, unit); }

    int cPlayerThink::sub() { return interop::call<0x4F9BE0, &cPlayerThink::sub>(this); }

    void cPlayerThink::changeState(int state, int sub, int step) { interop::call<0x4FB2A0, &cPlayerThink::changeState>(this, state, sub, step); }

    void cPlayerThink::think(uPlayerBase* unit) { interop::call<0x5077E0, &cPlayerThink::think>(this, unit); }

    int cPlayerThink::state() { return interop::call<0x8FBD10, &cPlayerThink::state>(this); }
}
