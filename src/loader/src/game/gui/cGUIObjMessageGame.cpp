// prog\game\gui\cGUIObjMessageGame.cpp: the path is a guess (see the header).

#include "game/gui/cGUIObjMessageGame.h"

#include "interop/interop.h"

namespace game::gui
{
    void cGUIObjMessageGame::clearMessageGame() { interop::call<0x5F2670, &cGUIObjMessageGame::clearMessageGame>(this); }
    void cGUIObjMessageGame::setMessage(const char* text) { interop::call<0x5F2E40, &cGUIObjMessageGame::setMessage>(this, text); }
}
