#pragma once

// prog\game\sound\sBH0Sound.cpp: the path is a guess, from the class's namespace.

#include "game/sound/sSoundManager.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::sound
{
    /// The game's sound (its DTI's parent is sSoundManager's).
    class sBH0Sound : public sSoundManager
    {
    public:
        /// Brings the BGM and ambience volumes back over `frames`, after the pause menu's start turned them down to 30%
        /// (0x643C10, 0x5CCC2A). The pause menu's phaseGameReset (0x5CCA04) calls it with uGUIPause::mFadeTime x
        /// mt::sMain::mFps. Our name (between DemoBGMFade and DemoMasterVolSet in the exe's name order).
        /// @address 0x643B00
        void DemoMasterVolReset(uint16_t frames);

        /// The game's sound.
        /// @address 0xDD20A0
        static inline sBH0Sound*& mpInstance = interop::ref<sBH0Sound*>(0xDD20A0);
    };
}
