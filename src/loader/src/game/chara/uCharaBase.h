#pragma once

// prog\game\chara\uCharaBase.cpp

#include "interop/interop.h"
#include "mt/uCoord.h"

#include <cstdint>

namespace game::scene
{
    class SceneInfo;
}

namespace game::chara
{
    /// The base of every character unit: the players, the enemies, the floor items. It derives from MT's uCoord
    /// through uBaseModel, uModel and game::unit::uGameModel, which aren't laid out here.
    class uCharaBase : public mt::uCoord
    {
    public:
        /// Extra hit area type's number (+0x16E0 + type * 4; type 0 or 1): 1 and 2 are the two places of the
        /// ventilation shaft room (0xA4) where item 0x66 or 0x7F may not be handed over.
        /// @address 0x522D80
        int getExtraAtariNo(int type) const;

        /// The unit's scene (+0xFF4).
        /// @address 0x526490
        scene::SceneInfo* getScene();
    };
}
