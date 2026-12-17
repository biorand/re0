#pragma once

// prog\game\chara\player\sPlayer.cpp

#include "game/chara/player/uPlayerBase.h"
#include "interop/interop.h"

#include <cstdint>

namespace game::chara
{
    /// The two players: the controlled one and the partner.
    /// @address vtable 0xCC98BC
    class sPlayer
    {
    public:
        /// The controlled player.
        /// @address 0x4EC780
        uPlayerBase* getMain();

        /// The two players: game::utility::cGameSystem<sPlayer>::m_instance.
        /// @address 0xDCBF3C
        static inline sPlayer*& m_instance = interop::ref<sPlayer*>(0xDCBF3C);
    };
}
