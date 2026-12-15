// prog\game\arrange\sArrange.cpp

#include "game/arrange/sArrange.h"

namespace game::arrange
{
    int sArrange::createUID(int room) { return interop::call<0x40FB10, &sArrange::createUID>(this, room); }

    int sArrange::getUID_AreaEnemyOffset(int room, int n) { return interop::call<0x40FE40, &sArrange::getUID_AreaEnemyOffset>(this, room, n); }

    int sArrange::getUID_AreaType(uint32_t room, uint8_t type, uint8_t id) { return interop::call<0x40FFC0, &sArrange::getUID_AreaType>(this, room, type, id); }

    int sArrange::getUID_AreaTypeOffset(uint32_t room, uint32_t type, uint32_t id, int nth) { return interop::call<0x410070, &sArrange::getUID_AreaTypeOffset>(this, room, type, id, nth); }

    chara::uCharaBase* sArrange::loadCharRaw(scene::SceneInfo* scene, uint32_t slot, uint32_t flags) { return interop::call<0x410BB0, &sArrange::loadCharRaw>(this, scene, slot, flags); }
}
