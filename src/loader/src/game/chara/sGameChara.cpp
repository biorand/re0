// prog\game\chara\sGameChara.cpp

#include "game/chara/sGameChara.h"

namespace game::chara
{
    bool sGameChara::isLoadEnd() { return interop::call<0x520240, &sGameChara::isLoadEnd>(this); }
}
