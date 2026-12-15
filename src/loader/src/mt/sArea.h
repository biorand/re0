#pragma once

// sArea: MT Framework's areas (the game's own, aTitle, aInGameStart and aGame, are in game/area/).

#include "interop/interop.h"
#include "mt/MtDTI.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// The area stack: the title, the game's start and the game are areas.
    class sArea
    {
    public:
        /// Changes to the area of type dti.
        /// @address vtable +0x28
        void changeArea(const MtDTI* dti) { interop::vcall<0x28, &sArea::changeArea>(this, dti); }

        uint8_t _00[0x3824];
        uint32_t mCount; ///< +0x3824, the areas on the stack.
        uint8_t _3828[0x382C - 0x3828];
        void* mpAreas[8]; ///< +0x382C, the stack, the current area last.

        /// The areas.
        /// @address 0xE2D8C0
        static inline sArea*& instance = interop::ref<sArea*>(0xE2D8C0);
    };
    static_assert(offsetof(sArea, mCount) == 0x3824);
    static_assert(offsetof(sArea, mpAreas) == 0x382C);
}
