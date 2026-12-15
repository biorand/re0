// prog\game\chara\enemy\uEnemy30.cpp

#include "game/chara/enemy/uEnemy30.h"

namespace game::chara
{
    void uEnemy30::pull(UnitRef target, float distance) { interop::call<0x4554C0, &uEnemy30::pull>(this, target, distance); }
}
