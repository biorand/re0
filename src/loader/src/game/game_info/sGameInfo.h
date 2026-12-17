#pragma once

// prog\game\game_info\sGameInfo.cpp: the exe has no path for it; the path is a guess (its namespace is game::game_info).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::game_info
{
    /// The game's state: the difficulty, the play time, the game-state flags and the start mode.
    class sGameInfo
    {
    public:
        /// Whether the game is in Wesker mode (+0x60).
        /// @return the byte (al).
        /// @address 0x59D440
        uint8_t isWeskerMode();

        /// Sets a game up the way the title's Load Game (0x5ECAFA) and New Game (0x5ED170) do before they start
        /// aInGameStart.
        /// @address 0x59D530
        void setWeskerMode(bool flag);

        /// The game-state flags (&mFlags).
        /// @address 0xA885B0
        uint32_t* getGameState2();

        /// Sets the mode aInGameStart starts with (mMode).
        /// @address 0xA891F0
        void setGameStartMode(int mode);

        uint8_t _00[0x34];
        int32_t mDifficulty; ///< +0x34, 0 Easy, 1 Normal, 2 Hard (title state 0x22 writes it, 0x5EC810).
        uint8_t _38[0x3C - 0x38];
        float mPlayTime; ///< +0x3C
        uint8_t _40[0x50 - 0x40];
        /// +0x50, the game-state flags: 0x2 the player is paused, 0x40 scene display off, 0x300 a room load runs,
        /// 0x800 BgSePause, 0x4000 the charas outside the current scene are frozen (0x526B30).
        uint32_t mFlags;
        int32_t mEventSkip; ///< +0x54, not 0 while an event is skipped.
        /// +0x58, whose position picks the camera cut: 0 the controlled character, 1 the partner (cRoomPhaseMain::move
        /// 0x6099F2 and cRoomPhaseEvent::move; thinkMotSSubChrDie3 sets 1 when the partner dies), 2 a script's camera
        /// (evCmd_CamChange and the others; evCmd_CamChkTypeReset and aInGameStart::initCommon set 0).
        int32_t mCameraTarget;
        /// +0x5C, 1 in the Leech Hunter (cRoomPhaseExit goes to aLeechHunterStartup, the game over to phase 0x15; the
        /// save screen copies a slot, op 4, while it is 1).
        int32_t mOmake;
        uint8_t _60[0x74 - 0x60];
        /// +0x74, the start mode aInGameStart runs (0x81BED0): 0 new game, 1 load, 2 New Game from a clear save, 3 the
        /// Leech Hunter.
        int32_t mMode;

        /// The game's state.
        /// @address 0xDCBE9C
        static inline sGameInfo*& m_instance = interop::ref<sGameInfo*>(0xDCBE9C);
    };
    static_assert(offsetof(sGameInfo, mDifficulty) == 0x34);
    static_assert(offsetof(sGameInfo, mPlayTime) == 0x3C);
    static_assert(offsetof(sGameInfo, mFlags) == 0x50);
    static_assert(offsetof(sGameInfo, mEventSkip) == 0x54);
    static_assert(offsetof(sGameInfo, mCameraTarget) == 0x58);
    static_assert(offsetof(sGameInfo, mOmake) == 0x5C);
    static_assert(offsetof(sGameInfo, mMode) == 0x74);
}
