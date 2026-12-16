// prog\game\gui\fade\uGUIFade.cpp: the path is a guess (see the header).

#include "game/gui/fade/uGUIFade.h"

namespace game::gui
{
    void uGUIFade::startBlackIn(float seconds) { interop::call<0x5AA2C0, &uGUIFade::startBlackIn>(this, seconds); }
    void uGUIFade::startBlackOutFromCurrent(float seconds) { interop::call<0x5AA4A0, &uGUIFade::startBlackOutFromCurrent>(this, seconds); }
}
