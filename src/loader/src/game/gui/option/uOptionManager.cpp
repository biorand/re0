// prog\game\gui\option\uOptionManager.cpp: the path is a guess (see the header).

#include "game/gui/option/uOptionManager.h"

namespace game::gui
{
    bool uOptionManager::isEnd() { return interop::call<0x5CB320, &uOptionManager::isEnd>(this); }
    void uOptionManager::move() { interop::call<0x5CB5A0, &uOptionManager::move>(this); }
    void uOptionManager::start() { interop::call<0x5CC350, &uOptionManager::start>(this); }
}
