// cSaveManager: the folder is a guess (see the header).

#include "game/save/cSaveManager.h"

namespace game
{
    void cSaveManager::applySlot(int slot) { interop::call<0x6127D0, &cSaveManager::applySlot>(this, slot); }

    void cSaveManager::opCreate() { interop::call<0x612AD0, &cSaveManager::opCreate>(this); }

    void cSaveManager::opDelete() { interop::call<0x612C40, &cSaveManager::opDelete>(this); }

    void cSaveManager::opSave() { interop::call<0x613080, &cSaveManager::opSave>(this); }

    void cSaveManager::capture(int slot) { interop::call<0x6136D0, &cSaveManager::capture>(this, slot); }
}
