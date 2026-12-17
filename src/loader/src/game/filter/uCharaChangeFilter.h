#pragma once

// prog\game\filter\uCharaChangeFilter.cpp: the path is a guess (the class's name is from its DTI).

#include <cstddef>
#include <cstdint>

namespace game::filter
{
    /// The character change's screen effect: it freezes a frame (sRender's frame cache), shows it blurred while the
    /// change happens under it, then fades it out to the live picture. The single-player change phase
    /// (cRoomPhaseChange::move 0x607100) plays sound effects 0xA4B and 0xA4C, starts it (sRoomControl::
    /// startCharaChangeFilterBlur 0x6110A0), changes the character once mState is 3, waits until mTimer reaches
    /// mBlurTime (0x599C90) and the cut is loaded, then fades it in (startCharaChangeFilterFadeIn(3.0) 0x611170).
    /// sRoomControl +0x60 holds it.
    /// @address vtable 0xCD8668, move 0x599D20, draw 0x58BDA0
    class uCharaChangeFilter
    {
    public:
        /// mState: 0 off; 1 started (the blur's start, 0x59B550), move asks sRender to cache the next frame
        /// (beginFrameCache 0x71D7A0); 2 that frame drawn; 3 the frozen frame shows (mTimer counts); 4 the fade-in
        /// (startFadeIn 0x59B5D0: mHold first, then mAlpha falls; it waits while sScrManager loads a cut, 0x625CE0);
        /// 5 the cache ends (endFrameCache 0x720450), then 0.
        enum State : uint32_t
        {
            kOff = 0,
            kStart = 1,
            kCaching = 2,
            kFrozen = 3,
            kFadeIn = 4,
            kEnd = 5,
        };

        uint8_t _00[0x40];
        float mAlpha;    ///< +0x40, the frozen frame's opacity: 1 from the start, falls to 0 in the fade-in.
        float mStep;     ///< +0x44, the fade-in's step per frame unit (mAlpha / sMain +0x38).
        uint8_t _48[0x4C - 0x48];
        float mTimer;    ///< +0x4C, frame units in state 3 (x2 when both characters are in one scene: mSameScene).
        float mBlurTime; ///< +0x50, 36: the change phase fades in once mTimer reaches it (0x599C90).
        uint32_t mState; ///< +0x54, State.
        uint8_t _58[0x80 - 0x58];
        uint8_t mSameScene; ///< +0x80, both characters were in one scene at the start (the time runs twice as fast).
        uint8_t _81[0x84 - 0x81];
        float mHold; ///< +0x84, the fade-in's hold before mAlpha falls (frame units; 3 from the change phase).

        /// The change phase's test before its fade-in (0x599C90).
        bool blurDone() const { return mState == kFrozen && mTimer >= mBlurTime; }
    };
    static_assert(offsetof(uCharaChangeFilter, mAlpha) == 0x40);
    static_assert(offsetof(uCharaChangeFilter, mTimer) == 0x4C);
    static_assert(offsetof(uCharaChangeFilter, mBlurTime) == 0x50);
    static_assert(offsetof(uCharaChangeFilter, mState) == 0x54);
    static_assert(offsetof(uCharaChangeFilter, mSameScene) == 0x80);
    static_assert(offsetof(uCharaChangeFilter, mHold) == 0x84);
}
