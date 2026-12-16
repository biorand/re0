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
        /// The camera follow: when the zone of the scene's cut still holds pos it returns false and changes nothing;
        /// otherwise (or with the cut at -1) it searches the scene's other camera zones for pos and sets the scene's
        /// cut to the nearest that holds it. It never changes the camera itself: cRoomPhaseMain::move calls it every
        /// frame with the followed character's place and changes the camera (cutChange) when it returns true, and
        /// CharChange2 calls it after a swap within one scene (0x569B36) and asks for the cut through
        /// sRoomControl::mNextCut. The object isn't used.
        /// @return whether it set a new cut.
        /// @address 0x53F7A0
        bool checkCameraAtari(scene::SceneInfo* scene, float* pos);

        /// The event collision.
        /// @address 0xDCE9DC
        static inline sEventCollision*& m_instance = interop::ref<sEventCollision*>(0xDCE9DC);
    };
}
