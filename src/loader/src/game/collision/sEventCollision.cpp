// prog\game\collision\sEventCollision.cpp

#include "game/collision/sEventCollision.h"

namespace game
{
    bool sEventCollision::followCamera(cScene* scene, float* pos) { return interop::call<0x53F7A0, &sEventCollision::followCamera>(this, scene, pos); }
}
