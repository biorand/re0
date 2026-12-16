#pragma once

// prog\game\gui\fade\uGUIFade.cpp: the path is a guess, after the other GUI units in gui\.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The screen fade's GUI unit (sFade's mpGUIFade). It runs on move line 22 (sFade::load adds it with
    /// sUnit::addBottom(0x16, ...)), which pause mode 6 stops, and draws below the pause menu (0x7FFFD28 < 0x7FFFD32).
    /// Black is MtColor::Black (0xDC20E0) with its alpha.
    /// @address vtable 0xCDA828
    class uGUIFade
    {
    public:
        /// Fades in from black over `seconds`: from the colour with alpha 0xFF to alpha 0, mFadeDone 0 (the status
        /// screen after its Options, 0x5D83FD, 0.5 s; the Options list's opening, 0x5C7D88, 0.5 s).
        /// @address 0x5AA2C0
        void startBlackIn(float seconds);

        /// Fades out to black over `seconds`, from where the fade is now (its colour, not transparent).
        /// @address 0x5AA4A0
        void startBlackOutFromCurrent(float seconds);

        uint8_t _00[0x274];
        uint32_t mColor;       ///< +0x274, the colour now (ARGB; alpha 0 clear, 0xFF black)
        uint32_t mColorStart;  ///< +0x278
        uint32_t mColorTarget; ///< +0x27C
        uint8_t mFadeDone; ///< +0x280, 1 once the fade is done. The title's intro and the door transition wait for it.
    };
    static_assert(offsetof(uGUIFade, mColor) == 0x274);
    static_assert(offsetof(uGUIFade, mColorTarget) == 0x27C);
    static_assert(offsetof(uGUIFade, mFadeDone) == 0x280);
}
