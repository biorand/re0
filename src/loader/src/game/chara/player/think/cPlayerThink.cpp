// prog\game\chara\player\think\cPlayerThink.cpp

#include "game/chara/player/think/cPlayerThink.h"

namespace game::chara
{
    int cPlayerThink::getAction() { return interop::call<0x4F9BE0, &cPlayerThink::getAction>(this); }
    int cPlayerThink::getStatus() { return interop::call<0x8FBD10, &cPlayerThink::getStatus>(this); }
}
