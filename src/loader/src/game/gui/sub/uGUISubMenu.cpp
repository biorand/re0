// prog\game\gui\sub\uGUISubMenu.cpp

#include "game/gui/sub/uGUISubMenu.h"

namespace game::gui
{
    void uGUISubMenu::setupItemBag() { interop::call<0x5E7240, &uGUISubMenu::setupItemBag>(this); }
    void uGUISubMenu::setupItemBagOnDivide() { interop::call<0x5E7370, &uGUISubMenu::setupItemBagOnDivide>(this); }
    void uGUISubMenu::setupPermit() { interop::call<0x5E7940, &uGUISubMenu::setupPermit>(this); }
    void uGUISubMenu::setupPlayerStatus() { interop::call<0x5E7C30, &uGUISubMenu::setupPlayerStatus>(this); }
}
