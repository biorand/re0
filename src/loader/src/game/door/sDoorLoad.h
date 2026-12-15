#pragma once

// prog\game\door\sDoorLoad.cpp

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::door
{
    /// The door transition played between rooms (see the Door Skip wiki page). Its move runs once a frame from
    /// cRoomPhaseDoorLoad::move (0x607900, room phase 4), which pops the phase once mDone is set.
    ///
    /// startLoadEx (0x552B50; startLoad and startLoadCam call it) sets mRoom, mEntry, mModel and mDirection,
    /// mTimer = 0, mState = 0 and mNextState = -1, and clears +0x42 and mDone.
    ///
    /// By state (mState):
    ///   0  fade out (0.5 s), start loading the door arcs (loadDoorResource, 0x551FA0: arc\game\d\d%02x, the model,
    ///      motion, camera, door\scene\d%02x%d, its light and its sound list) -> 1
    ///   1  the fade is done -> 2
    ///   2  the arcs are loaded: the door model and scene (setupScene, 0x5527C0), the door's motion (startDoorMotion,
    ///      0x5529B0, sets mTimer from the motion length), fade in (0.5 s) -> 4; door model 0x6F plays sound 0xB600
    ///      first -> 3
    ///   3  that sound is over -> door motion, fade in -> 4
    ///   4  the door plays. While mTimer is not 0 it counts down by 2 * dt, and once isNextAreaLoadEnd (0x551CC0)
    ///      returns true (the next room's files have loaded, then the partner's part) the room is changed with
    ///      moveNextArea, once (+0x28 = 1). In the timer's last second the screen fades out (0.3 s); with the room
    ///      loaded -> 5
    ///   5  waits for the timer, the fade, the door motion (isDoorMotionEnd) and the door sound (+0x3C, unless
    ///      mNoSoundWait; unloadDoorSe stops it), then sets the new room up and finishes: mDone = 1, mNextState = -1.
    /// @address vtable 0xCD3120
    class sDoorLoad
    {
    public:
        /// Whether the door's motion has finished. State 5 waits for it.
        /// @address 0x551C70
        bool isDoorMotionEnd();

        /// Runs a frame of the transition (vtable +0x18).
        /// @address 0x552300
        void move();

        /// Changes room to mRoom, mEntry: sRoomControl::moveRoom(mRoom, mEntry, 0x20001) (0x610C60).
        /// @address 0x552720
        void moveNextArea();

        uint8_t _00[0x20];
        int mRoom;   ///< +0x20, the room to go to.
        int mEntry;  ///< +0x24, its entry point.
        uint8_t _28[0x2C - 0x28];
        float mTimer; ///< +0x2C, seconds of door left; set from the door's motion in state 2.
        uint8_t _30[0x34 - 0x30];
        int mModel;     ///< +0x34, the door model (0 = the vents' plain fade: no door model, no door sound).
        int mDirection; ///< +0x38, the door's direction.
        uint8_t _3C[0x40 - 0x3C];
        uint8_t mNoSoundWait; ///< +0x40, state 5 doesn't wait for the door sound (+0x3C) when set.
        uint8_t _41[0x43 - 0x41];
        uint8_t mDone;  ///< +0x43, the transition is over.
        int mState;     ///< +0x44, see the class.
        int mNextState; ///< +0x48, applied to mState at the start of the update when it isn't -1 (and not reset).

        /// The door transition: game::utility::cGameSystem<sDoorLoad>::m_instance.
        /// @address 0xDCBEB8
        static inline sDoorLoad*& m_instance = interop::ref<sDoorLoad*>(0xDCBEB8);
    };
    static_assert(offsetof(sDoorLoad, mRoom) == 0x20);
    static_assert(offsetof(sDoorLoad, mEntry) == 0x24);
    static_assert(offsetof(sDoorLoad, mTimer) == 0x2C);
    static_assert(offsetof(sDoorLoad, mModel) == 0x34);
    static_assert(offsetof(sDoorLoad, mDirection) == 0x38);
    static_assert(offsetof(sDoorLoad, mNoSoundWait) == 0x40);
    static_assert(offsetof(sDoorLoad, mDone) == 0x43);
    static_assert(offsetof(sDoorLoad, mState) == 0x44);
    static_assert(offsetof(sDoorLoad, mNextState) == 0x48);
}
