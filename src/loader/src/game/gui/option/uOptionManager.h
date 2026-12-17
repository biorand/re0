#pragma once

// prog\game\gui\option\uOptionManager.cpp: the path is a guess (its GUIs are ui\11_option\option_*).

#include "game/config/sGameConfig.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The Options menu: the top list and its pages (see the Options Menu wiki page). The title makes one (uGUITitle,
    /// 0x5EDC68) and so does the in-game status screen (sSubMenu::mpOption). It and its pages run on move line 22
    /// (sUnit::addBottom 0x16), which pause mode 6 stops.
    /// @address vtable 0xCDFDA8
    class uOptionManager
    {
    public:
        /// Whether it closed since the last call: reads and clears mEnded (under its lock).
        /// @address 0x5CB320
        bool isEnd();

        /// The menu's frame: runs mState (table 0x5CC08C). mState 0x15 releases the pages, then sets mState 0 and
        /// mEnded, or 0x16 after Quit Game.
        /// @address 0x5CB5A0
        void move();

        /// Opens the top list (from mState 0 only): copies the options (sGameConfig::outputSaveData) and the key
        /// bindings to compare them on closing, stops the sounds (FXStopAll), loads the option archives, mState 1.
        /// @address 0x5CC350
        void start();

        /// cUnit's flags: kUnitActive (it moves) and kUnitDrawn. The status screen turns both on for all of its units
        /// when the inventory opens (0x5D8315) and off when it closes (0x5D8D32); sSubMenu::initialize leaves them off.
        static constexpr uint32_t kUnitActive = 0x400;
        static constexpr uint32_t kUnitDrawn = 0x800;

        uint8_t _00[0x0C];
        uint32_t mUnitFlags; ///< +0x0C, cUnit's flags (above)
        uint8_t _10[0x49 - 0x10];
        uint8_t mEnded;  ///< +0x49, set when it closes (mState 0x15 -> 0)
        uint8_t _4A;
        /// +0x4B, made for the game (the status screen's): no Language, a Quit Game entry (0x5C8980).
        uint8_t mInGame;
        /// +0x4C, Quit Game was chosen: mState 0x15 stops the rumble, closes the pause menu
        /// (sGamePause::forceDisableGamePause) and goes to the title (state 0x16, aTitle).
        uint8_t mQuit;
        uint8_t _4D[0x54 - 0x4D];
        int32_t mState; ///< +0x54, 0 closed, 1..0x14 the list and the pages (table 0x5CC08C), 0x15 closing.
        /// +0x58, the options when the list opened (start, 0x5CC3B2): isChangedSaveData compares them on closing.
        game::config::sGameConfig::SaveData mStartConfig;
    };
    static_assert(offsetof(uOptionManager, mUnitFlags) == 0x0C);
    static_assert(offsetof(uOptionManager, mEnded) == 0x49);
    static_assert(offsetof(uOptionManager, mInGame) == 0x4B);
    static_assert(offsetof(uOptionManager, mQuit) == 0x4C);
    static_assert(offsetof(uOptionManager, mState) == 0x54);
    static_assert(offsetof(uOptionManager, mStartConfig) == 0x58);
}
