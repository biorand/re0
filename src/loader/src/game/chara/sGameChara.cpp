// prog\game\chara\sGameChara.cpp

#include "game/chara/sGameChara.h"

namespace game::chara
{
    void sGameChara::charDelete(uCharaBase* unit) { interop::call<0x51F460, &sGameChara::charDelete>(this, unit); }

    uCharaBase* sGameChara::getInfoUID(int slot) { return interop::call<0x51FED0, &sGameChara::getInfoUID>(this, slot); }
}
