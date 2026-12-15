// The room scripts' manager (see sEventScript.h).

#include "game/script/sEventScript.h"

namespace game::script
{
    uint32_t sEventScript::exec(int room, int index, int type) { return interop::call<0x57F800, &sEventScript::exec>(this, room, index, type); }

    EV_CONTEXT* sEventScript::running(int room, int index) { return interop::call<0x57F840, &sEventScript::running>(this, room, index); }

    sEventScript::Record* sEventScript::getTrigInfo(int room, int index) { return interop::call<0x57FD70, &sEventScript::getTrigInfo>(this, room, index); }
}
