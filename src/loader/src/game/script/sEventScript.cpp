// prog\game\script\sEventScript.cpp: the path is a guess (see the header).

#include "game/script/sEventScript.h"

namespace game::script
{
    uint8_t sEventScript::checkItem2(uint32_t room, int id) { return interop::call<0x57E9B0, &sEventScript::checkItem2>(this, room, id); }
    uint8_t sEventScript::checkItem3(uint32_t room, int id) { return interop::call<0x57E9F0, &sEventScript::checkItem3>(this, room, id); }
    uint8_t sEventScript::checkItem(uint32_t room, int id) { return interop::call<0x57EA30, &sEventScript::checkItem>(this, room, id); }
}
