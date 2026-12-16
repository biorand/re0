// sSaveManager: the folder is a guess (see the header).

#include "game/save/sSaveManager.h"

namespace game::save
{
    bool sSaveManager::load(int slot) { return interop::call<0x613C40, &sSaveManager::load>(this, slot); }
}
