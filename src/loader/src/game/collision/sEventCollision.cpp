// prog\game\collision\sEventCollision.cpp

#include "game/collision/sEventCollision.h"

namespace game::collision
{
    bool sEventCollision::checkCameraAtari(scene::SceneInfo* scene, float* pos) { return interop::call<0x53F7A0, &sEventCollision::checkCameraAtari>(this, scene, pos); }
}
