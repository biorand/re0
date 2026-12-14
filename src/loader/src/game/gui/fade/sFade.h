#pragma once

// prog\game\gui\fade\sFade.cpp: the path is a guess, next to uGUIFade.

#include "game/gui/fade/uGUIFade.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game
{
    /// The screen fade.
    class sFade
    {
    public:
        uint8_t _00[0x20];
        uGUIFade* mpGUIFade; ///< +0x20, its GUI unit; null until the GUI is up.

        /// The screen fade.
        /// @address 0xDCBEA4
        static inline sFade*& instance = interop::ref<sFade*>(0xDCBEA4);
    };
    static_assert(offsetof(sFade, mpGUIFade) == 0x20);
}
