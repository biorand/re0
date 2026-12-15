#pragma once

// prog\game\collision\sEventCollision.cpp

#include "game/scene/SceneInfo.h"
#include "interop/interop.h"

namespace game::collision
{
    /// The event collision: the trigger zones and the camera zones (it loads all four file suffixes,
    /// 0x61CF30..0x61D0DF).
    /// @address vtable 0xCD1A3C
    class sEventCollision
    {
    public:
        /// The camera follow: with the scene's cut at -1 it searches every camera zone of the scene for pos and
        /// sets the cut to the nearest that holds it. CharChange2 calls it after a swap within one scene
        /// (0x569B36). The object isn't used.
        /// @return whether a zone holds pos.
        /// @address 0x53F7A0
        bool checkCameraAtari(scene::SceneInfo* scene, float* pos);

        /// The event collision.
        /// @address 0xDCE9DC
        static inline sEventCollision*& m_instance = interop::ref<sEventCollision*>(0xDCE9DC);
    };
}
