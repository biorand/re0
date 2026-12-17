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

        /// The area number of baseRoom (SceneInfo::mBaseRoom). The inventory's item use branches on it: area 0x27 asks
        /// the room's scripts (sEventScript::checkItem2), and areas 8, 0x11, 0x6B, 0x70, 0x98 and 0x9E check the
        /// item's lay-down event.
        /// @address 0x61FF70
        static int xlateAreaNoRev(uint32_t baseRoom);

        /// The scenes.
        /// @address 0xDCBF40
        static inline sSceneInfo*& m_instance = interop::ref<sSceneInfo*>(0xDCBF40);
    };
}
