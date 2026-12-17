#pragma once

// prog\game\scene\sSceneInfo.cpp

#include "game/scene/SceneInfo.h"
#include "interop/interop.h"

#include <cstdint>

namespace game::scene
{
    /// The four scenes (the current room and the ones loaded next to it).
    /// @address vtable 0xCE83A4
    class sSceneInfo
    {
    public:
        /// The current scene.
        /// @address 0x61A2B0
        SceneInfo* getCurrentScene();

        /// The area number of a base room (SceneInfo::mBaseRoom): 0x27 and the item event places 8, 0x11, 0x6B, 0x70,
        /// 0x98, 0x9E are the ones the inventory's item selection knows.
        /// @address 0x61FF70
        static int xlateAreaNoRev(uint32_t room);

        /// The scenes.
        /// @address 0xDCBF40
        static inline sSceneInfo*& m_instance = interop::ref<sSceneInfo*>(0xDCBF40);
    };
}
