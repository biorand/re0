#pragma once

// SceneInfo: the exe has no path for it; the folder is a guess, next to prog\game\scene\sSceneInfo.cpp.

#include <cstddef>
#include <cstdint>

namespace game::scene
{
    /// One of the four scenes sSceneInfo holds (a room, its camera and its units). A unit's scene is
    /// uCharaBase::mpScene.
    class SceneInfo
    {
    public:
        uint8_t _00[0x04];
        uint32_t mFlags;   ///< +0x04, 0x1 in use (loaded).
        int32_t mBaseRoom; ///< +0x08, the base room: what the trigger scan (0x568270) is given.
        int32_t mRoom;     ///< +0x0C, the room, its variant included.
        int32_t mCut;      ///< +0x10, the camera cut (-1 = none yet).
        uint8_t _14[0x20 - 0x14];
        float mOrigin[3];  ///< +0x20, sArrange's records are relative to it (saveRoomOnExit subtracts it).
        uint8_t _2C[0x9908 - 0x2C];
        void* mpCameraData; ///< +0x9908, a ResourcePtr: the camera zones the camera follow (0x53F7A0) searches.
    };
    static_assert(offsetof(SceneInfo, mFlags) == 0x04);
    static_assert(offsetof(SceneInfo, mBaseRoom) == 0x08);
    static_assert(offsetof(SceneInfo, mRoom) == 0x0C);
    static_assert(offsetof(SceneInfo, mCut) == 0x10);
    static_assert(offsetof(SceneInfo, mOrigin) == 0x20);
    static_assert(offsetof(SceneInfo, mpCameraData) == 0x9908);
}
