#pragma once

// prog\game\gui\title\uGUITitle.cpp: the path is a guess, after gui\save\uGUISave and gui\file\uGUIFile.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The title screen's GUI unit: the intro movie, the title menu and the attract demos (see the Title Screen wiki
    /// page). Its move (vtable +0x20, 0x5EBAD0) runs uGameGUI::move (0x5EFB50), then, while +0x254 is set, switches
    /// on mState through the jump table 0x5EBD18. Each entry is a stub: mov ecx, esi; pop esi; jmp <state>.
    ///
    /// The constructor (0x5EA530) starts it in state 4, or in 6 / 0x1F when it comes back from a game (bytes
    /// 0xDCC130 / 0xDCC131). The movies go through game::movie::sEventMovie (*0xDCBEB0): requestMovie(id) 0x5FC820,
    /// isFinish 0x5FC740, isCancel (skipped by a key) 0x5FC6A0; the ids are in the table 0xD99540.
    ///   0  plays mclb (0x2E) -> 1: when it ends -> 2, when it is skipped -> movieToPressStart
    ///   2  plays playdemo (0x2D) -> 3: when it ends -> 4, when it is skipped -> movieToPressStart
    ///   4  initMovie: waits for the fade, then plays mt10_<jp|us|eu> (0x2C) -> 5: when it ends or is skipped ->
    ///      movieToPressStart
    ///   6  the title appears; 7 "Press any key" (movePressStart, 0x5ECEC0)
    /// At boot only state 4 runs, so mt10 is the intro movie. In state 7 the idle timer (a game::utility::GameTimer at
    /// +0x28C, 15 s, set by state 6) is advanced and checked by GameTimer::updateSecond (called at 0x5ECED4). When it
    /// has run out the attract starts: state 0 when sGameConfig::getRegion (0x544C20) is 1 (the "jp" movies), else
    /// state 2, so playdemo and then mt10.
    /// @address vtable 0xCE2A08
    class uGUITitle
    {
    public:
        /// State 4: waits for the fade (sFade's uGUIFade, mFadeDone == 1), then plays the intro movie (mt10) and
        /// moves to state 5.
        /// @address 0x5EB280
        void initMovie();

        /// Fades in over 0.5 s, turns the title's GUI on and moves to state 6.
        /// @address 0x5EDA00
        void movieToPressStart();

        /// mState: the main menu (0x1F opens it, 0x20 takes input), and the end of the Extras' start (0x3A, which
        /// does nothing more: the title waits for the area change).
        static constexpr int kStateMenuOpen = 0x1F;
        static constexpr int kStateMenu = 0x20;
        static constexpr int kStateStarted = 0x3A;
        /// mUnitFlags: drawn.
        static constexpr uint32_t kUnitDrawn = 0x800;

        uint8_t _00[0x0C];
        uint32_t mUnitFlags; ///< +0x0C, cUnit's flags (0x800 drawn)
        uint8_t _10[0x27C - 0x10];
        int mState; ///< +0x27C, 0..0x3A: see the class.

        /// Set when a game goes back to the title so that it opens at its main menu (state 0x1F): the game over
        /// (sGameOver::youAreDeadUpdate, 0x5AE775), the pause menu's Quit Game (0x6017BA), the Options' Quit Game
        /// (0x5CBEA7). cRoomPhaseExit goes to the title only while it is 1. Our name.
        /// @address 0xDCC131
        static inline uint8_t& sBackToMenu = interop::ref<uint8_t>(0xDCC131);
    };
    static_assert(offsetof(uGUITitle, mUnitFlags) == 0x0C);
    static_assert(offsetof(uGUITitle, mState) == 0x27C);
}
