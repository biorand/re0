#pragma once

// prog\game\game_info\sGameInfo.cpp: the exe has no path for it; the path is a guess (its namespace is game::game_info).

#include <cstddef>
#include <cstdint>

namespace game::game_info
{
    /// The game's counts that the results screen shows (uGUIResult::initResultRank 0x5CFBA0): sGameInfo +0x38
    /// (sGameInfo::getGameState). It is saved with the game (sGameInfo::outputSaveData 0x59D4A0).
    class GameState
    {
    public:
        int32_t mSaveCount;       ///< +0x00, +1 in cRoomPhaseSave::enter (0x60B951); the results show at most 99.
        float mPlayTime;          ///< +0x04, the play time in frames; it gives the rank.
        uint8_t _08[0x12 - 0x08];
        uint16_t mKillCount;      ///< +0x12, +1 in sEnemy::notifyEnemyDead (0x417CD9) for the main player; at most 999.
        uint16_t mShotCount;      ///< +0x14, +1 in cPlayerThink::notifyAttack (0x4FA7CF); at most 9999.
        uint16_t mRecoveryCount;  ///< +0x16, +1 in sAchievementUnlocker::onUseItem (0x404298); at most 999.
    };
    static_assert(offsetof(GameState, mSaveCount) == 0x00);
    static_assert(offsetof(GameState, mPlayTime) == 0x04);
    static_assert(offsetof(GameState, mKillCount) == 0x12);
    static_assert(offsetof(GameState, mShotCount) == 0x14);
    static_assert(offsetof(GameState, mRecoveryCount) == 0x16);
}
