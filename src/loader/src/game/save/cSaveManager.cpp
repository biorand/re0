// cSaveManager: the folder is a guess (see the header).

#include "game/save/cSaveManager.h"

namespace game::save
{
    void cSaveManager::applyGameData(int slot) { interop::call<0x6127D0, &cSaveManager::applyGameData>(this, slot); }

    void cSaveManager::applySystemData() { interop::call<0x612910, &cSaveManager::applySystemData>(this); }

    bool cSaveManager::create() { return interop::call<0x612A50, &cSaveManager::create>(this); }

    void cSaveManager::execCreate() { interop::call<0x612AD0, &cSaveManager::execCreate>(this); }

    void cSaveManager::execDestroy() { interop::call<0x612C40, &cSaveManager::execDestroy>(this); }

    void cSaveManager::execLoad() { interop::call<0x612E30, &cSaveManager::execLoad>(this); }

    void cSaveManager::execSave() { interop::call<0x613080, &cSaveManager::execSave>(this); }

    bool cSaveManager::load(int type) { return interop::call<0x613390, &cSaveManager::load>(this, type); }

    bool cSaveManager::save(int type, int storeMode) { return interop::call<0x6134C0, &cSaveManager::save>(this, type, storeMode); }

    void cSaveManager::storeGameData(int slot) { interop::call<0x6136D0, &cSaveManager::storeGameData>(this, slot); }
}
