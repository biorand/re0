#pragma once

// Larger inventory (inventory.cpp): 8 slots per character, per game.

#include "game/gui/sub/uGUISubMenu.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace enhanced
{
    // Makes room for 8-slot bags and installs the bag code (whenever the game code matches). Each game
    // has its own size: a new game takes Options > Enhanced > Inventory size (InventorySizeSetting), a
    // save keeps it. Must run before the game creates sItem (deferred init does).
    void InstallInventory();
    bool InventoryInstalled();
    // The game code matches the Jan 28 2025 build: the setting can be offered.
    bool InventorySitesOk();
    // Slots per bag now: 6 or 8.
    int InventorySlots();
    // Changes the bags' size now (the debug menu): 6 or 8 (8 only with the screen's port, submenu.cpp).
    void InventorySetSlots(int slots);
    // The inventory screen port's view of the slots past six, or nullptr when not installed.
    game::gui::uGUISubMenu::SlotCells* InventorySlotCells();
    // Options > Enhanced > Inventory size: 6 or 8 (optionsmenu.cpp).
    int InventorySizeSetting();

    // A character's bag (0 Rebecca, 1 Billy) as the game uses it now, or nullptr before sItem exists.
    uint8_t* CharacterBag(int character);

    // Save data (called by itembox.cpp's data0.bin hooks). Read: if the file ends with our block, reads
    // it and returns its size (the rest of the file is the game's and the item box's); else 0. Write:
    // appends our block. Both do nothing unless the inventory is installed.
    size_t InventoryReadSaveBlock(const uint8_t* file, size_t size);
    void InventoryAppendSaveBlock(std::vector<uint8_t>& tail);
}
