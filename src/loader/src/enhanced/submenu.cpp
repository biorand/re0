// The inventory screen's state machine in C++, so that the screen can show bags of 8 slots (inventory.cpp gives it
// the fourth row through uGUISubMenu::SlotCells) and the item box works with them (itembox.cpp, through
// uGUISubMenu::ItemBox).
//
// The hook: uGUISubMenu::moveSubMenuMain (0x5E1D10, the inventory's state machine) gets a 5-byte jmp
// (rel32) over its first five bytes (push ebp; mov ebp,esp; and esp,-16) to Hook_MoveSubMenuMain, which calls the
// port. The original's body is then never run. Before it writes, InstallSubmenuPort checks that the whole original
// (0x5E1D10-0x5E5854: its code, then its jump tables from 0x5E5778) is the Jan 28 2025 build's (FNV-1a hash) and
// that its first bytes are those above, so another mod's patch inside it (a table entry too) keeps the original
// running.
//
// When it runs: whenever the original is the Jan 28 2025 build's, unless enhanced-debug.ini has submenu_port=0. It is
// installed after the inventory (whose SlotCells it takes) and before the item box. The item box patches bytes inside
// the original when the original runs; with the port it writes none of them there and sets uGUISubMenu::spItemBox
// instead, which the port calls at the same places (`// itembox.cpp 0x...`). So the hash is taken over the untouched
// original, and the item box works with bags of 6 and of 8. Without the port (the code differs, or submenu_port=0)
// the item box patches the original, as before, and the bags stay at 6 (inventory.cpp).
//
// Where the port lives: game/gui/sub/uGUISubMenu.cpp, uGUISubMenu::moveSubMenuMain.

#include "submenu.h"

#include "game/gui/sub/uGUISubMenu.h"
#include "hook.h"
#include "inventory.h"
#include "loader.h"
#include "log.h"

#include <cstdint>
#include <cstring>

namespace
{
    constexpr uintptr_t kMoveSubMenuMain = 0x5E1D10;
    constexpr uintptr_t kMoveSubMenuMainEnd = 0x5E5854; // its code, then its jump tables (0x5E5778..)
    // FNV-1a (32-bit) of the original's bytes, kMoveSubMenuMain..kMoveSubMenuMainEnd.
    constexpr uint32_t kMoveSubMenuMainHash = 0x60D212F2;
    // Its first bytes: push ebp; mov ebp,esp; and esp,-16 (the jmp goes over them).
    constexpr uint8_t kEntry[5] = {0x55, 0x8B, 0xEC, 0x83, 0xE4};

    // Whether the jmp is written (SubmenuPortInstalled).
    bool s_installed = false;

    // FNV-1a (32-bit), the hash of the original's bytes that the check compares.
    uint32_t Fnv1a(const uint8_t* data, size_t size)
    {
        uint32_t hash = 0x811C9DC5u;
        for (size_t i = 0; i < size; i++)
        {
            hash ^= data[i];
            hash *= 0x01000193u;
        }
        return hash;
    }

    // The original is __thiscall without arguments (menu in ecx, nothing on the stack), which is __fastcall with
    // one argument. Not guarded: a fault in the port stops the game as one in the original would.
    void __fastcall Hook_MoveSubMenuMain(game::gui::uGUISubMenu* menu)
    {
        menu->moveSubMenuMain();
    }
}

namespace enhanced
{
    void InstallSubmenuPort()
    {
        if (DebugSubmenuPortOff())
        {
            Log("submenu: the original inventory screen runs (enhanced-debug.ini submenu_port=0; bags stay at 6 slots)");
            return;
        }
        const auto code = reinterpret_cast<const uint8_t*>(kMoveSubMenuMain);
        const uint32_t hash = Fnv1a(code, kMoveSubMenuMainEnd - kMoveSubMenuMain);
        if (hash != kMoveSubMenuMainHash || std::memcmp(code, kEntry, sizeof(kEntry)) != 0)
        {
            Log("submenu: the original inventory screen runs: uGUISubMenu::moveSubMenuMain (0x%08X) differs from the Jan 28 2025 "
                "build (hash 0x%08X, expected 0x%08X)",
                static_cast<unsigned>(kMoveSubMenuMain), static_cast<unsigned>(hash),
                static_cast<unsigned>(kMoveSubMenuMainHash));
            return;
        }
        uint8_t jmp[5] = {kJmpRel32};
        const auto rel = static_cast<int32_t>(CodeAddress(&Hook_MoveSubMenuMain) - (kMoveSubMenuMain + 5));
        std::memcpy(jmp + 1, &rel, 4);
        if (!WriteMemory(reinterpret_cast<void*>(kMoveSubMenuMain), jmp, sizeof(jmp)))
        {
            Log("submenu: error: could not write 0x%08X; the original runs", static_cast<unsigned>(kMoveSubMenuMain));
            return;
        }
        s_installed = true;
        game::gui::uGUISubMenu::spSlotCells = InventorySlotCells();
        Log("submenu: uGUISubMenu::moveSubMenuMain runs the C++ port");
    }

    bool SubmenuPortInstalled()
    {
        return s_installed;
    }
}
