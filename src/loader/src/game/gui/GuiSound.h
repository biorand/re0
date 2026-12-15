#pragma once

// Our name: the menus' sound call (0x800 decide, 0x801 cancel, 0x802 cursor, 0x805 refused).

namespace game
{
    /// Plays menu sound id.
    /// @address 0x5EECC0
    int playGuiSound(int id);
}
