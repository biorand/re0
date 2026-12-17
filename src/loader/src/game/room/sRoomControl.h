#pragma once

// prog\game\room\sRoomControl.cpp

#include "game/filter/uCharaChangeFilter.h"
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

        /// Starts the character change's screen effect (mpCharaChangeFilter, see uCharaChangeFilter): its state 1,
        /// with "one scene" when the main and sub characters (sPlayer) share a scene. Nothing without the filter.
        /// @address 0x6110A0
        void startCharaChangeFilterBlur();

        /// The character change's fade-in (uCharaChangeFilter::startFadeIn 0x59B5D0): hold frame units (> 0: the
        /// frozen frame stays opaque that long first; the change phase passes 3). Nothing without the filter.
        /// @address 0x611170
        void startCharaChangeFilterFadeIn(float hold);

        uint8_t _00[0x30];
        /// +0x30, a camera cut asked for, else -1: cRoomPhaseMain::move (0x6095EA) clears it, and when sScrManager's
        /// shown cut (+0x1E8) isn't that cut it sets the current scene's cut to it and changes the camera
        /// (cutChange 0x60D4F0). CharChange2 asks for the cut checkCameraAtari found at the new character
        /// (0x569B8F). Without it the camera stays on its cut until the followed character leaves that cut's zone
        /// (checkCameraAtari only answers a change: the main phase's own follow, 0x609A23 / 0x609A5D).
        int32_t mNextCut;
        uint8_t _34[0x60 - 0x34];
        filter::uCharaChangeFilter* mpCharaChangeFilter; ///< +0x60, the character change's screen effect (null early on).
        uint8_t _64[0xB8 - 0x64];
        cRoomPhaseManager mPhases; ///< +0xB8
        uint8_t _F8[0x120 - 0xF8];
        uint32_t mStartState; ///< +0x120, the start step's (0x60EA10) state: 0 caption, 1 its wait, 2..6 the room plays.

        /// The room.
        /// @address 0xDCBEB4
        static inline sRoomControl*& m_instance = interop::ref<sRoomControl*>(0xDCBEB4);
    };
    static_assert(offsetof(sRoomControl, mNextCut) == 0x30);
    static_assert(offsetof(sRoomControl, mpCharaChangeFilter) == 0x60);
    static_assert(offsetof(sRoomControl, mPhases) == 0xB8);
    static_assert(offsetof(sRoomControl, mStartState) == 0x120);
}
