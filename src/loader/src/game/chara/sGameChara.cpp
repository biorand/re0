// prog\game\chara\sGameChara.cpp

#include "game/chara/sGameChara.h"

namespace game
{
    void sGameChara::deleteUnit(uCharaBase* unit) { interop::call<0x51F460, &sGameChara::deleteUnit>(this, unit); }

    uCharaBase* sGameChara::unitOfSlot(int slot) { return interop::call<0x51FED0, &sGameChara::unitOfSlot>(this, slot); }
}
