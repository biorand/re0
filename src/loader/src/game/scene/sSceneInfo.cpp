// prog\game\scene\sSceneInfo.cpp

#include "game/scene/sSceneInfo.h"

namespace game::scene
{
    SceneInfo* sSceneInfo::getCurrentScene() { return interop::call<0x61A2B0, &sSceneInfo::getCurrentScene>(this); }
    int sSceneInfo::xlateAreaNoRev(uint32_t baseRoom) { return interop::call<0x61FF70, &sSceneInfo::xlateAreaNoRev>(baseRoom); }
}
