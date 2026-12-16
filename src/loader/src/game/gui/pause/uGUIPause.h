#pragma once

// prog\game\gui\pause\uGUIPause.cpp: the path is a guess (its GUI is ui\24_pause\pause).

#include "game/gui/uGameGUI.h"
#include "interop/interop.h"
#include "mt/cGUIInstance.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The pause menu (sGamePause::mpGUI, on move line 29, which pause mode 6 doesn't stop). Two rows of text, "Back"
    /// (message 0x8A of group 0, help 0x8C) and "Quit Game" (0x8B, help 0x8D, then the Yes/No dialog 0x8E), 40 px
    /// apart. Its GUI (ui\24_pause\pause) has the instances Null_pause, i_pause (the title), i_exit and i_reset (the
    /// rows: child 1 the text mes_*, child 2 the mouse area touch_*), i_arrow (the cursor) and iMes_message (the help
    /// line).
    ///
    /// move (vtable +0x20) runs uGameGUI::move, then, once the GUI is loaded (+0x254), mState (table 0x5CC8A0):
    ///   1  start (0x5CCB40): texts, the cursor to row 0 (y 400), BGM and ambience at 0.3, sound 0x800 -> 2
    ///   2  shown (cUnit flag 0x800) -> 3
    ///   3  input (0x5CCC60): Cancel or Start (sPad +0xB70 | 8 in getPadTrigger, which has Esc), or Alt: sound 0x801
    ///      -> 5. Up / Down move mCursor (it wraps at 2) and the arrow by 40 px; a click picks a row. Confirm on
    ///      Back: sound 0x800, sGamePause::mPauseGrace = 1 -> 5. On Quit Game: sound 0x800 -> 4.
    ///   4  the Yes/No dialog (0x5CCA30): Yes -> mResult 1, 5 (and the BGM fades); No -> 3
    ///   5  phaseGameReset (0x5CC9B0): once the dialog is gone, the volumes back -> 6
    ///   6  hidden, mState 0: isEndGUI (vtable +0xD8) says done, and sGamePause closes the menu.
    /// @address vtable 0xCDFE68
    class uGUIPause : public uGameGUI
    {
    public:
        /// Hides it and sets mState 0 (sGamePause::disableGamePause calls it).
        /// @address 0x5CC7D0
        void end();

        /// The choice: 0 back to the game, 1 Quit Game.
        /// @address 0x5CC800
        int getResult();

        /// The per-frame work (above; vtable +0x20).
        /// @address 0x5CC820
        void move();

        /// Binds the GUI once it is loaded (vtable +0xDC): the rows, the arrow, the help line and the rows' texts and
        /// areas, by instance index (2 i_exit, 3 i_reset, 4 i_arrow, 5 iMes_message).
        /// @address 0x5CC8F0
        void onLoadEnd();

        /// mUnitFlags: drawn.
        static constexpr uint32_t kUnitDrawn = 0x800;
        /// mState's values.
        static constexpr int kStateStart = 1;
        static constexpr int kStateInput = 3;
        static constexpr int kStateQuitDialog = 4;
        static constexpr int kStateClose = 5;
        /// The rows' spacing (0xCBDF74) and the arrow's y on row 0 (state 1).
        static constexpr float kRowSpacing = 40.0f;
        static constexpr float kArrowY = 400.0f;
        /// The texts (message group 0, message_commonmsg).
        static constexpr int kMessageBack = 0x8A;
        static constexpr int kMessageQuit = 0x8B;
        static constexpr int kHelpBack = 0x8C;
        static constexpr int kHelpQuit = 0x8D;

        uint8_t _00[0x0C];
        uint32_t mUnitFlags; ///< +0x0C, cUnit's: 0x400 it moves (start), 0x800 it is drawn (state 2), both cleared by end
        uint8_t _10[0x254 - 0x10];
        uint8_t mLoaded; ///< +0x254, uGameGUI's: its GUI is loaded and bound (onLoadEnd ran)
        uint8_t _255[0x260 - 0x255];
        int32_t mState;   ///< +0x260
        int32_t mStep;    ///< +0x264, the dialog's step in state 4
        int32_t mCursor;  ///< +0x268, 0 Back, 1 Quit Game
        int32_t mResult;  ///< +0x26C
        float mVolume;    ///< +0x270, 0.3: the BGM and ambience while it is open
        float mFadeTime;  ///< +0x274
        mt::cGUIInstAnimation* mpExit;  ///< +0x278, i_exit (row 0)
        mt::cGUIInstAnimation* mpReset; ///< +0x27C, i_reset (row 1)
        mt::cGUIInstAnimation* mpArrow; ///< +0x280, i_arrow
        void* mpHelp;                   ///< +0x284, iMes_message (a cGUIInstMessage)
        mt::cGUIObject* mpExitText;     ///< +0x288, mes_exit
        mt::cGUIObject* mpResetText;    ///< +0x28C, mes_reset
        mt::cGUIObject* mpExitArea;     ///< +0x290, touch_exit
        mt::cGUIObject* mpResetArea;    ///< +0x294, touch_reset
    };
    static_assert(offsetof(uGUIPause, mUnitFlags) == 0x0C);
    static_assert(offsetof(uGUIPause, mLoaded) == 0x254);
    static_assert(offsetof(uGUIPause, mState) == 0x260);
    static_assert(offsetof(uGUIPause, mCursor) == 0x268);
    static_assert(offsetof(uGUIPause, mResult) == 0x26C);
    static_assert(offsetof(uGUIPause, mpExit) == 0x278);
    static_assert(offsetof(uGUIPause, mpArrow) == 0x280);
    static_assert(offsetof(uGUIPause, mpHelp) == 0x284);
    static_assert(offsetof(uGUIPause, mpExitText) == 0x288);
    static_assert(offsetof(uGUIPause, mpResetArea) == 0x294);
}
