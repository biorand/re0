#pragma once

// The inventory screen's state machine in C++ (submenu.cpp): game::gui::uGUISubMenu::moveSubMenuMain.

namespace enhanced
{
    // Points the game's uGUISubMenu::moveSubMenuMain (0x5E1D10) at the C++ port (game/gui/sub/uGUISubMenu.cpp), unless
    // anything changed the original or enhanced-debug.ini has submenu_port=0. Runs after InstallInventory (the port
    // takes its SlotCells) and before InstallItemBox (which then hooks into the port instead of patching the original,
    // so the original is still untouched when its hash is checked here).
    void InstallSubmenuPort();
    // Whether the port runs instead of the original.
    bool SubmenuPortInstalled();
}
