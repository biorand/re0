#pragma once

// prog\game\system\sGamePause.cpp: the path is a guess.

namespace game::pause
{
    /// The pause modes and the pause menu (its move 0x601700 opens the menu on its key).
    class sGamePause
    {
    public:
        /// Opens the pause menu.
        /// @address 0x600FF0
        void enableGamePause();
    };
}
