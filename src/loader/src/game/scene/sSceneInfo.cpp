// prog\game\scene\sSceneInfo.cpp

#include "game/scene/sSceneInfo.h"

namespace game::scene
{
    void sSceneInfo::changeCamera(uint32_t cut, uint32_t flag) { interop::call<0x618C10, &sSceneInfo::changeCamera>(this, cut, flag); }

    void sSceneInfo::entryChara(SceneInfo* scene, chara::uCharaBase* unit) { interop::call<0x619E30, &sSceneInfo::entryChara>(this, scene, unit); }

    int sSceneInfo::getRoomNo(uint32_t sceneRoom) { return interop::call<0x61A4A0, &sSceneInfo::getRoomNo>(sceneRoom); }
    int sSceneInfo::getStageNo(uint32_t sceneRoom) { return interop::call<0x61A520, &sSceneInfo::getStageNo>(sceneRoom); }

    void sSceneInfo::leaveChara(chara::uCharaBase* unit) { interop::call<0x61B100, &sSceneInfo::leaveChara>(this, unit); }

    void sSceneInfo::saveLocateAll(uint32_t all) { interop::call<0x61D460, &sSceneInfo::saveLocateAll>(this, all); }

    void sSceneInfo::sceneDelete(SceneInfo* scene) { interop::call<0x61DDE0, &sSceneInfo::sceneDelete>(this, scene); }
}
