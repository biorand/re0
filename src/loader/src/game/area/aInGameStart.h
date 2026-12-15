#pragma once

// aInGameStart: the exe has no path for it; the folder is a guess.

#include "interop/interop.h"
#include "mt/MtDTI.h"

#include <cstdint>

namespace game
{
    /// The game's start: sets up a new game (sGameState::mMode 0, 0x4057A0) or a loaded one (mode 1, 0x405460),
    /// then changes to aGame.
    /// @address vtable 0xCB5A68
    class aInGameStart
    {
    public:
        /// Its vtable: an area's first word.
        static constexpr uintptr_t kVtable = 0xCB5A68;

        /// Its type, to change to it (mt::sArea::changeArea).
        /// @address 0xDCBFE4
        static inline mt::MtDTI& DTI = interop::ref<mt::MtDTI>(0xDCBFE4);
    };
}
