#pragma once

// sGameState: the exe has no path for it; the folder is a guess.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game
{
    /// The game's state: the difficulty, the play time, the game-state flags and the start mode.
    class sGameState
    {
    public:
        /// Sets a game up the way the title's Load Game (0x5ECAFA) and New Game (0x5ED170) do before they start
        /// aInGameStart.
        /// @address 0x59D530
        void restore(bool flag);

        /// The game-state flags (&mFlags).
        /// @address 0xA885B0
        uint32_t* flags();

        /// Sets the mode aInGameStart starts with (mMode).
        /// @address 0xA891F0
        void setMode(int mode);

        uint8_t _00[0x34];
        int32_t mDifficulty; ///< +0x34, 0 Easy, 1 Normal, 2 Hard (title state 0x22 writes it, 0x5EC810).
        uint8_t _38[0x3C - 0x38];
        float mPlayTime; ///< +0x3C
        uint8_t _40[0x50 - 0x40];
        /// +0x50, the game-state flags: 0x2 the player is paused, 0x40 scene display off, 0x300 a room load runs,
        /// 0x800 BgSePause, 0x4000 the charas outside the current scene are frozen (0x526B30).
        uint32_t mFlags;
        int32_t mEventSkip; ///< +0x54, not 0 while an event is skipped.
        uint8_t _58[0x74 - 0x58];
        int32_t mMode; ///< +0x74, the start mode aInGameStart runs (0x81BED0): 0 new game, 1 load.

        /// The game's state.
        /// @address 0xDCBE9C
        static inline sGameState*& instance = interop::ref<sGameState*>(0xDCBE9C);
    };
    static_assert(offsetof(sGameState, mDifficulty) == 0x34);
    static_assert(offsetof(sGameState, mPlayTime) == 0x3C);
    static_assert(offsetof(sGameState, mFlags) == 0x50);
    static_assert(offsetof(sGameState, mEventSkip) == 0x54);
    static_assert(offsetof(sGameState, mMode) == 0x74);
}
