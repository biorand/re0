#pragma once

// aGame: the exe has no path for it; the folder is a guess.

#include <cstdint>

namespace game::area
{
    /// The game's area (the rooms).
    /// @address vtable 0xCB5968
    class aGame
    {
    public:
        /// Its vtable: an area's first word.
        static constexpr uintptr_t kVtable = 0xCB5968;
    };
}
