// prog\game\system\sAccountManager.cpp: the path is a guess.

#include "game/system/sAccountManager.h"
#include "interop/interop.h"

namespace game::account
{
    bool sAccountManager::isExecTitleReturn() { return interop::call<0x402550, &sAccountManager::isExecTitleReturn>(this); }
}
