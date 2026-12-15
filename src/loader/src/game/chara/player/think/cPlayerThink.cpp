// prog\game\chara\player\think\cPlayerThink.cpp

#include "game/chara/player/think/cPlayerThink.h"

namespace game::chara
{
    int cPlayerThink::getAction() { return interop::call<0x4F9BE0, &cPlayerThink::getAction>(this); }

    void cPlayerThink::setRoutine(int state, int sub, int step) { interop::call<0x4FB2A0, &cPlayerThink::setRoutine>(this, state, sub, step); }

    void cPlayerThink::updatePad(uPlayerBase* unit) { interop::call<0x5077E0, &cPlayerThink::updatePad>(this, unit); }

    int cPlayerThink::getStatus() { return interop::call<0x8FBD10, &cPlayerThink::getStatus>(this); }
}
