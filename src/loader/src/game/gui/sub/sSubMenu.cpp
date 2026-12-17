// prog\game\gui\sub\sSubMenu.cpp

#include "game/gui/sub/sSubMenu.h"

namespace game::gui
{
    mt::rTexture* sSubMenu::getItemTexture(int id) { return interop::call<0x5D79B0, &sSubMenu::getItemTexture>(this, id); }
    bool sSubMenu::isItemGetMenu() { return interop::call<0x5DCA80, &sSubMenu::isItemGetMenu>(this); }
}
