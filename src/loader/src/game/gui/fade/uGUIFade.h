#pragma once

// prog\game\gui\fade\uGUIFade.cpp: the path is a guess, after the other GUI units in gui\.

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The screen fade's GUI unit (sFade's mpGUIFade).
    class uGUIFade
    {
    public:
        uint8_t _00[0x280];
        uint8_t mFadeDone; ///< +0x280, 1 once the fade is done. The title's intro and the door transition wait for it.
    };
    static_assert(offsetof(uGUIFade, mFadeDone) == 0x280);
}
