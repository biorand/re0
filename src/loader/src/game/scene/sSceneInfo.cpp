// prog\game\scene\sSceneInfo.cpp

#include "game/scene/sSceneInfo.h"

namespace game
{
    void sSceneInfo::setCameraCut(uint32_t cut, uint32_t flag) { interop::call<0x618C10, &sSceneInfo::setCameraCut>(this, cut, flag); }

    void sSceneInfo::addChara(cScene* scene, uCharaBase* unit) { interop::call<0x619E30, &sSceneInfo::addChara>(this, scene, unit); }

    void sSceneInfo::removeChara(uCharaBase* unit) { interop::call<0x61B100, &sSceneInfo::removeChara>(this, unit); }

    void sSceneInfo::storeScenes(uint32_t all) { interop::call<0x61D460, &sSceneInfo::storeScenes>(this, all); }

    void sSceneInfo::teardownScene(cScene* scene) { interop::call<0x61DDE0, &sSceneInfo::teardownScene>(this, scene); }
}
