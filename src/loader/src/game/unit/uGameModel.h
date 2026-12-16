#pragma once

// prog\game\unit\uGameModel.cpp

#include "interop/interop.h"

#include <cstdint>

namespace game::unit
{
    /// A game model: the units drawn. Its fields aren't laid out yet (uCharaBase has the ones co-op reads), so it
    /// is an empty base here.
    class uGameModel
    {
    public:
        /// Hides the model for reason bit (visible = false), or takes that reason back. The model is drawn while
        /// no reason is left: 2 a scene change (setCurrentScene), 8 is co-op's (the other player is elsewhere).
        /// @address 0x6534F0
        void setModelVisible(uint32_t bit, bool visible);

        /// +0x158, MT's uBaseModel alpha, 1 opaque (uCharaBase::mTransparency is the same field): for a model that
        /// isn't a chara, such as a player's attached model (uPlayerBase::mpAttachModel).
        static constexpr uint32_t kTransparencyOffset = 0x158;
        float& transparency() { return *reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(this) + kTransparencyOffset); }
    };
}
