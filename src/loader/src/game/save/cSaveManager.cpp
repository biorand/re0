// cSaveManager: the folder is a guess (see the header).

#include "game/save/cSaveManager.h"

namespace game::save
{
    void cSaveManager::applyGameData(int slot) { interop::call<0x6127D0, &cSaveManager::applyGameData>(this, slot); }

    void cSaveManager::execCreate() { interop::call<0x612AD0, &cSaveManager::execCreate>(this); }

    void cSaveManager::execDestroy() { interop::call<0x612C40, &cSaveManager::execDestroy>(this); }

    void cSaveManager::execSave() { interop::call<0x613080, &cSaveManager::execSave>(this); }

    bool cSaveManager::load(int type) { return interop::call<0x613390, &cSaveManager::load>(this, type); }

    void cSaveManager::storeGameData(int slot) { interop::call<0x6136D0, &cSaveManager::storeGameData>(this, slot); }
}
