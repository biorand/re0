#pragma once

// The inventory screen's state machine in C++ (submenu.cpp): game::gui::uGUISubMenu::moveSubMenuMain.

namespace enhanced
{
    // With enhanced-debug.ini submenu_port=1, points the game's uGUISubMenu::moveSubMenuMain (0x5E1D10) at the C++
    // port (game/gui/sub/uGUISubMenu.cpp). Not with the item box or the inventory size on (both patch the original's
    // code, which the port doesn't run), nor when anything else changed the original. Runs after InstallItemBox.
    void InstallSubmenuPort();
    // Whether the port runs instead of the original.
    bool SubmenuPortInstalled();
}
