// prog\game\arrange\sArrange.cpp

#include "game/arrange/sArrange.h"

namespace game
{
    int sArrange::alloc(int room) { return interop::call<0x40FB10, &sArrange::alloc>(this, room); }

    int sArrange::enemyNode(int room, int n) { return interop::call<0x40FE40, &sArrange::enemyNode>(this, room, n); }

    int sArrange::findNode(uint32_t room, uint8_t type, uint8_t id) { return interop::call<0x40FFC0, &sArrange::findNode>(this, room, type, id); }

    int sArrange::find(uint32_t room, uint32_t type, uint32_t id, int nth) { return interop::call<0x410070, &sArrange::find>(this, room, type, id, nth); }

    uCharaBase* sArrange::spawnUnit(cScene* scene, uint32_t slot, uint32_t flags) { return interop::call<0x410BB0, &sArrange::spawnUnit>(this, scene, slot, flags); }
}
