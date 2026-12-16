#pragma once

// prog\game\gui\title\uGUITitle.cpp: the path is a guess, after gui\save\uGUISave and gui\file\uGUIFile.

#include "game/utility/GameTimer.h"
#include "interop/interop.h"
#include "mt/cGUIVarInt.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The title screen's GUI unit: the intro movie, the title menu and the attract demos (see the Title Screen wiki
    /// page). Its update (vtable +0x20, 0x5EBAD0) runs the GUI unit's 0x5EFB50, then, while +0x254 is set, switches
    /// on mState through the jump table 0x5EBD18. Each entry is a stub: mov ecx, esi; pop esi; jmp <state>.
    ///
    /// The constructor (0x5EA530) starts it in state 4, or in 6 / 0x1F when it comes back from a game (bytes
    /// 0xDCC130 / 0xDCC131). The movies go through sEventMovie (*0xDCBEB0): play 0x5FC820(id), done 0x5FC740,
    /// skipped by a key 0x5FC6A0; the ids are in the table 0xD99540.
    ///   0  plays mclb (0x2E) -> 1: when it ends -> 2, when it is skipped -> toTitle
    ///   2  plays playdemo (0x2D) -> 3: when it ends -> 4, when it is skipped -> toTitle
    ///   4  intro: waits for the fade, then plays mt10_<jp|us|eu> (0x2C) -> 5: when it ends or is skipped -> toTitle
    ///   6  the title appears; 7 "Press any key"
    /// At boot only state 4 runs, so mt10 is the intro movie. In state 7 the idle timer (a cTimer at +0x28C, 15 s,
    /// set by state 6) is advanced and checked by cTimer::update (called at 0x5ECED4). When it has run out the
    /// attract starts: state 0 when 0x544C20 is 1 (the "jp" movies), else state 2, so playdemo and then mt10.
    /// @address vtable 0xCE2A08
    class uGUITitle
    {
    public:
        /// Makes the "Press any key" prompt (state 6, called at 0x5EBBE9).
        /// @address 0x5EAB80
        void createPrompt();

        /// State 4: waits for the fade (sFade's uGUIFade, mFadeDone == 1), then plays the intro movie (mt10) and
        /// moves to state 5.
        /// @address 0x5EB280
        void initMovie();

        /// Its update (vtable +0x20).
        /// @address 0x5EBAD0
        void move();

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
        uint8_t _280[0x28C - 0x280];
        game::utility::GameTimer mIdleTimer; ///< +0x28C, 15 s in state 7, then the attract.
        uint8_t _2A0[0x360 - 0x2A0];
        mt::cGUIVarInt* mpMenu; ///< +0x360, the title menu's sequence variable.

        /// Set when a game goes back to the title so that it opens at its main menu (state 0x1F): the game over
        /// (sGameOver::youAreDeadUpdate, 0x5AE775), the pause menu's Quit Game (0x6017BA), the Options' Quit Game
        /// (0x5CBEA7). cRoomPhaseExit goes to the title only while it is 1. Our name.
        /// @address 0xDCC131
        static inline uint8_t& sBackToMenu = interop::ref<uint8_t>(0xDCC131);
    };
    static_assert(offsetof(uGUITitle, mUnitFlags) == 0x0C);
    static_assert(offsetof(uGUITitle, mState) == 0x27C);
    static_assert(offsetof(uGUITitle, mIdleTimer) == 0x28C);
    static_assert(offsetof(uGUITitle, mpMenu) == 0x360);
}
