#pragma once

// aInGameStart: the exe has no path for it; the folder is a guess.

#include "interop/interop.h"
#include "mt/MtDTI.h"

#include <cstdint>

namespace game::area
{
    /// The game's start: sets up a new game (sGameInfo::mMode 0, 0x4057A0) or a loaded one (mode 1, 0x405460),
    /// then changes to aGame.
    /// @address vtable 0xCB5A68
    class aInGameStart
    {
    public:
        /// Starts the game the way sGameInfo::mMode says (vtable +0x18): initCommon (0x4051D0), then 0 initNewGame,
        /// 1 initLoad (applies sSaveManager::mSlot), 2 initRestart (New Game from a clear save), 3 initOmake (the Leech
        /// Hunter).
        /// @address 0x405140
        void init();

        /// Its vtable: an area's first word.
        static constexpr uintptr_t kVtable = 0xCB5A68;

        /// Its type, to change to it (mt::sArea::jump).
        /// @address 0xDCBFE4
        static inline mt::MtDTI& DTI = interop::ref<mt::MtDTI>(0xDCBFE4);
    };
}
