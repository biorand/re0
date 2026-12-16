#pragma once

// prog\game\room\phase\cRoomPhaseManager.cpp

#include <cstddef>
#include <cstdint>

namespace game::room
{
    /// The room's phases (main, message, inventory, map, event, door...): the current one and a stack of the ones
    /// under it. sRoomControl runs it (0x60A230 on +0xB8); pushPhase pushes (0x60A340), 0x610DF0 pops (0x60A330).
    class cRoomPhaseManager
    {
    public:
        uint8_t _00[0x14];
        int32_t mPhase;        ///< +0x14, the current phase.
        int32_t mPending;      ///< +0x18, the requested one.
        int32_t mStack[8];     ///< +0x1C, the phases under the current one.
        int32_t mDepth;        ///< +0x3C
    };
    static_assert(offsetof(cRoomPhaseManager, mPhase) == 0x14);
    static_assert(offsetof(cRoomPhaseManager, mPending) == 0x18);
    static_assert(offsetof(cRoomPhaseManager, mStack) == 0x1C);
    static_assert(offsetof(cRoomPhaseManager, mDepth) == 0x3C);
}
