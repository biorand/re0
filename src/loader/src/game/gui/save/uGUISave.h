#pragma once

// prog\game\gui\save\uGUISave.cpp

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game
{
    /// The Save Game list (and the title's Load Game). Its update (vtable +0x20, 0x5D2A70) runs a page by mMode,
    /// with mStep:
    ///   1 setup (0x5D31D0), 2 fade in (0x5D3400), 3 the first page (0x5D2E00; only a save screen gets here, the
    ///   title's Load Game goes 2 -> 7), 4 the list, 6 the save worker (0x5D3C00 -> 0x5D1D00), 9 "Return to title
    ///   screen without saving?" (0x5D3010: Yes -> 10), 10 fade out (0x5D3100: then 0x0B when mToTitle is set,
    ///   else 0x0C, close), 0x0B to the title (0x5D3B50: sArea changeArea(aTitle)).
    /// @address vtable 0xCE07E0
    class uGUISave
    {
    public:
        /// Runs a frame of the screen (vtable +0x20). __fastcall with this in ecx, which is __thiscall without
        /// arguments.
        /// @address 0x5D2A70
        void update();

        uint8_t _00[0x3E4];
        uint8_t mToTitle; ///< +0x3E4, page 10 goes to the title.
        uint8_t _3E5[0x3E8 - 0x3E5];
        int32_t mMode; ///< +0x3E8, the page.
        int32_t mStep; ///< +0x3EC, the page's step.
    };
    static_assert(offsetof(uGUISave, mToTitle) == 0x3E4);
    static_assert(offsetof(uGUISave, mMode) == 0x3E8);
    static_assert(offsetof(uGUISave, mStep) == 0x3EC);
}
