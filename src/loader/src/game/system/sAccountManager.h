#pragma once

// prog\game\system\sAccountManager.cpp: the path is a guess.

namespace game::account
{
    /// The player's account (profile and sign-in).
    class sAccountManager
    {
    public:
        /// Busy (+0x28 == 2): sRoomControl's move and the up-cut timer wait while it is.
        /// @address 0x402550
        bool isExecTitleReturn();
    };
}
