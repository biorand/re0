#pragma once

// prog\game\system\sGamePause.cpp: the path is a guess.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    class uGUIPause;
}

namespace game::pause
{
    /// The pause modes and the pause menu (its move 0x601700 opens the menu on its key: the pad's Start, the keyboard's
    /// Alt, or the window going inactive). Opening it turns sGameUnit pause mode 6 on (every move line but 0, 7, 20, 29
    /// and 30), stops the sounds and the play time.
    /// @address vtable 0xCE5DBC
    class sGamePause
    {
    public:
        /// Closes the pause menu, but only while pause mode 6 is on (it tests the mode first).
        /// @address 0x600F10
        void disableGamePause();

        /// Opens the pause menu, if isPossibleGamePause says it can: pause mode 6 on, mState 1, the menu's start.
        /// @address 0x600FF0
        void enableGamePause();

        /// Closes the pause menu whatever the pause modes say (the Options menu's Quit Game, 0x5CBE70, before it goes to
        /// the title).
        /// @address 0x601130
        void forceDisableGamePause();

        /// Whether pause mode 6 is on (it reads sGameUnit only). sRoomControl::move skips the room's phases while it is
        /// (0x610BF0), the play time stops (0x59D5A0), and the title return closes the menu (0x40230A).
        /// @address 0x6014B0
        bool isGamePause();

        /// Whether the menu may open now (enableGamePause asks): no movie, the room phase allows it (cRoomPhaseManager
        /// asks the current phase, vtable +0x28: the main phase in its play state, the map and the messages say yes; a
        /// door, an event, the death say no), no door, no Options of the status screen, no dialog, and the save
        /// manager idle.
        /// @address 0x6014D0
        bool isPossibleGamePause();

        /// The per-frame work (vtable +0x18): pause mode 3 follows game-state flag 0x8000, then updateGamePause
        /// (0x601700): in mState 0, opens the menu on the window going inactive, the pad's Start (sPad +0x1A0 bit 8)
        /// or the keyboard's Alt (sKeyboard trigger bit 0x40000: VK_MENU); in mState 1, closes it once the menu is
        /// done (uGUIPause::getResult 0: back to the game; 1: to the title, 0xDCC131 = 1 and aTitle).
        /// @address 0x601610
        void move();

        /// Whether the pause menu is open (mState 1).
        bool isMenuOpen() const { return mState == 1; }

        uint8_t _00[0x20];
        gui::uGUIPause* mpGUI; ///< +0x20, the menu (initGamePause 0x601420 makes it, on move line 29).
        int32_t mState; ///< +0x24, 0 closed (its key opens it), 1 open, 2 waits for the window's focus (0x601726).
        /// +0x28, set by the menu's choices (0x6016F0); while set, updateGamePause clears it once Confirm and Cancel
        /// are up (isValidPauseGrace 0x601600 reads it).
        uint8_t mPauseGrace;
        uint8_t mKeyEnabled; ///< +0x29, the menu's key is read (state 0 opens nothing while 0).

        /// The pause menu.
        /// @address 0xDCBEA8
        static inline sGamePause*& m_instance = interop::ref<sGamePause*>(0xDCBEA8);
    };
    static_assert(offsetof(sGamePause, mpGUI) == 0x20);
    static_assert(offsetof(sGamePause, mState) == 0x24);
    static_assert(offsetof(sGamePause, mPauseGrace) == 0x28);
    static_assert(offsetof(sGamePause, mKeyEnabled) == 0x29);
}
