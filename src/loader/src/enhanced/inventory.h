#pragma once

// Larger inventory (inventory.cpp): 8 or 10 slots per character.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace enhanced
{
    // Reads Options > Enhanced > Inventory size (InventorySizeSetting) and, for 8 or 10, makes the bags
    // bigger and installs the bag code. Must run before the game creates sItem (deferred init does).
    void InstallInventory();
    bool InventoryInstalled();
    // The game code matches the Jan 28 2025 build: the setting can be offered.
    bool InventorySitesOk();
    // Slots per bag now: 6, 8 or 10.
    int InventorySlots();
    // Options > Enhanced > Inventory size: 6, 8 or 10 (optionsmenu.cpp).
    int InventorySizeSetting();

    // Every frame (the debug menu's tool hook): writes the inventory screen's bag views back once it closed.
    void InventoryTick();

    // A character's bag (0 Rebecca, 1 Billy) as the game uses it now, or nullptr before sItem exists.
    uint8_t* CharacterBag(int character);

    // Save data (called by itembox.cpp's data0.bin hooks). Read: if the file ends with our block, reads
    // it and returns its size (the rest of the file is the game's and the item box's); else 0. Write:
    // appends our block. Both do nothing unless the inventory is installed.
    size_t InventoryReadSaveBlock(const uint8_t* file, size_t size);
    void InventoryAppendSaveBlock(std::vector<uint8_t>& tail);
}
