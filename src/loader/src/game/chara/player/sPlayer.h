#pragma once

// prog\game\chara\player\sPlayer.cpp

#include "game/chara/player/uPlayerBase.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    /// The two players: the controlled one and the partner (see the Co-op wiki page).
    /// @address vtable 0xCC98BC
    class sPlayer
    {
    public:
        /// Swaps the players: 0 the other one (zapping), 1 Rebecca, 2 Billy controlled.
        /// @address 0x4ECC30
        void playerChange(int mode);

        /// Refreshes both units (their vtable +0x104), as CharChange2 does after a swap.
        /// @address 0x4ECCF0
        void resetAfterChg();

        /// Reloads the costume of a player type (0 Rebecca, 1 Billy) from sPlayerCostume.
        /// @address 0x4EBCC0
        void changePlayerCostume(int type);

        /// Sets the team mode: follow (1) or stay (0).
        /// @address 0x4ECDF0
        void setPlayerTrace(uint8_t follow);

        /// The partner. EventProc 24 asks it for the valve turner (0x5839D5).
        /// @address 0x96CD30
        uPlayerBase* getSub();

        uint8_t _00[0x2C];
        uPlayerBase* mpControlled; ///< +0x2C, slot 0.
        uint8_t _30[0x3C - 0x30];
        uPlayerBase* mpPartner; ///< +0x3C, slot 1.
        uint8_t mTeamMode;      ///< +0x40, 1 follow.

        /// The players.
        /// @address 0xDCBF3C
        static inline sPlayer*& m_instance = interop::ref<sPlayer*>(0xDCBF3C);
    };
    static_assert(offsetof(sPlayer, mpControlled) == 0x2C);
    static_assert(offsetof(sPlayer, mpPartner) == 0x3C);
    static_assert(offsetof(sPlayer, mTeamMode) == 0x40);
}
