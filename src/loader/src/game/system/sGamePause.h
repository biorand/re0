#pragma once

// prog\game\system\sGamePause.cpp: the path is a guess.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::pause
{
    /// The pause modes and the pause menu (its move 0x601700 opens the menu on its key: the pad's Start, the keyboard's
    /// Alt, or the window going inactive). Opening it turns sGameUnit pause mode 6 on (every move line but 0, 7, 20, 29
    /// and 30), stops the sounds and the play time.
    class sGamePause
    {
    public:
        /// Closes the pause menu, but only while pause mode 6 is on (it tests the mode first).
        /// @address 0x600F10
        void disableGamePause();

        /// Opens the pause menu.
        /// @address 0x600FF0
        void enableGamePause();

        /// Whether pause mode 6 is on (it reads sGameUnit only). sRoomControl::move skips the room's phases while it is
        /// (0x610BF0), the play time stops (0x59D5A0), and the title return closes the menu (0x40230A).
        /// @address 0x6014B0
        bool isGamePause();

        /// Whether the pause menu is open (mState 1).
        bool isMenuOpen() const { return mState == 1; }

        uint8_t _00[0x24];
        int32_t mState; ///< +0x24, 0 closed (its key opens it), 1 open, 2 waits for the window's focus (0x601726).

        /// The pause menu.
        /// @address 0xDCBEA8
        static inline sGamePause*& m_instance = interop::ref<sGamePause*>(0xDCBEA8);
    };
    static_assert(offsetof(sGamePause, mState) == 0x24);
}
