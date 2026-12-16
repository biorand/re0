// prog\game\chara\enemy\uEnemy35.cpp

#include "game/chara/enemy/uEnemy35.h"

namespace game::chara
{
    void uEnemy35::onUpdate() { interop::call<0x46CFF0, &uEnemy35::onUpdate>(this); }
    void uEnemy35::smallBatDead() { interop::call<0x46D9C0, &uEnemy35::smallBatDead>(this); }
    void uEnemy35::smallBatRevive(const float* pos) { interop::call<0x46DA40, &uEnemy35::smallBatRevive>(this, pos); }
}
