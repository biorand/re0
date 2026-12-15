// prog\game\system\sAccountManager.cpp: the path is a guess.

#include "game/system/sAccountManager.h"
#include "interop/interop.h"

namespace game
{
    bool sAccountManager::isBusy() { return interop::call<0x402550, &sAccountManager::isBusy>(this); }
}
