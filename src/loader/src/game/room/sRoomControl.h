#pragma once

// prog\game\room\sRoomControl.cpp

#include "game/room/phase/cRoomPhaseManager.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::room
{
    /// The room: its phases and its start (see the Co-op wiki page). Its move (0x610BB0) stops while the game is
    /// unfocused, the pause menu is open or sAccountManager is busy.
    /// @address vtable 0xCE75D8
    class sRoomControl
    {
    public:
        /// The room start's camera: takes the scene's cut once (here asserts without a camera zone). Called at
        /// 0x60E0DF; its object is taken to be this one (inferred).
        /// @address 0x60E290
        uint32_t loadCutAfter();

        /// The start step's state 0 (from 0x60EA2F): sets up the room's start and opens the start caption; true
        /// when it did.
        /// @address 0x60F710
        bool loadRoomFirstInit();

        /// Requests phase (pushed over the current one): 9 Change (zap), 13 event, 14 dead...
        /// @address 0x610E00
        void pushPhase(int phase);

        uint8_t _00[0xB8];
        cRoomPhaseManager mPhases; ///< +0xB8
        uint8_t _F8[0x120 - 0xF8];
        uint32_t mStartState; ///< +0x120, the start step's (0x60EA10) state: 0 caption, 1 its wait, 2..6 the room plays.

        /// The room.
        /// @address 0xDCBEB4
        static inline sRoomControl*& m_instance = interop::ref<sRoomControl*>(0xDCBEB4);
    };
    static_assert(offsetof(sRoomControl, mPhases) == 0xB8);
    static_assert(offsetof(sRoomControl, mStartState) == 0x120);
}
