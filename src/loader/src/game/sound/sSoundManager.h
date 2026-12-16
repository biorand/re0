#pragma once

// prog\game\sound\sSoundManager.cpp: the path is a guess, from the class's namespace.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::sound
{
    /// The game's sound manager (the base of sBH0Sound, whose instance is the one in use).
    class sSoundManager
    {
    public:
        /// Pauses the pausable sounds (each one's vtable +0x18) and sets mPaused: while it is set, playSoundImpl
        /// (0x64AB7B) queues new pausable sounds (32 entries at +0xDBC) instead of playing them. The pause menu's
        /// start (0x5CCC35) calls it. Our name (between MyDTI::newInstance and playBgm in the exe's name order).
        /// @address 0x64A7A0
        void pauseSound();

        /// Clears mPaused. `discard` 0 resumes the paused sounds and plays the queued ones; 1 stops and frees both.
        /// The pause menu's phaseGameReset (0x5CCA11) calls it with 0, on Back and on Quit Game. Our name (after
        /// resumeBGM in the exe's name order).
        /// @address 0x64B050
        void resumeSound(bool discard);

        uint8_t _000[0xED8];
        uint8_t mPaused; ///< +0xED8, see pauseSound
    };
    static_assert(offsetof(sSoundManager, mPaused) == 0xED8);
}
