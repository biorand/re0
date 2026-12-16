// prog\game\sound\sSoundManager.cpp: the path is a guess (see the header).

#include "game/sound/sSoundManager.h"

namespace game::sound
{
    void sSoundManager::pauseSound() { interop::call<0x64A7A0, &sSoundManager::pauseSound>(this); }
    void sSoundManager::resumeSound(bool discard) { interop::call<0x64B050, &sSoundManager::resumeSound>(this, discard); }
}
