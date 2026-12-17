// prog\game\gui\sub\sSubMenu.cpp

#include "game/gui/sub/sSubMenu.h"

namespace game::gui
{
    bool sSubMenu::isItemGetMenu() { return interop::call<0x5DCA80, &sSubMenu::isItemGetMenu>(this); }
}
