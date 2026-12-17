#pragma once

// The inventory screen's state machine in C++ (submenu.cpp): game::gui::uGUISubMenu::moveSubMenuMain.

namespace enhanced
{
    // Points the game's uGUISubMenu::moveSubMenuMain (0x5E1D10) at the C++ port (game/gui/sub/uGUISubMenu.cpp) when
    // the inventory size is installed (the port knows 8-slot bags) or enhanced-debug.ini has submenu_port=1. Not with
    // the item box on (it patches the original's code, which the port doesn't run), nor when anything else changed
    // the original. Runs after InstallInventory and InstallItemBox.
    void InstallSubmenuPort();
    // Whether the port runs instead of the original.
    bool SubmenuPortInstalled();
}
