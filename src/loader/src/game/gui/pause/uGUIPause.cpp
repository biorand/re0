// prog\game\gui\pause\uGUIPause.cpp: the path is a guess (see the header).

#include "game/gui/pause/uGUIPause.h"

namespace game::gui
{
    void uGUIPause::end() { interop::call<0x5CC7D0, &uGUIPause::end>(this); }
    int uGUIPause::getResult() { return interop::call<0x5CC800, &uGUIPause::getResult>(this); }
    void uGUIPause::move() { interop::call<0x5CC820, &uGUIPause::move>(this); }
    void uGUIPause::onLoadEnd() { interop::call<0x5CC8F0, &uGUIPause::onLoadEnd>(this); }
}
