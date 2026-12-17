#pragma once

// SceneInfo: the exe has no path for it; the folder is a guess, next to prog\game\scene\sSceneInfo.cpp.

#include <cstddef>
#include <cstdint>

namespace game::scene
{
    /// One of the four scenes sSceneInfo holds (a room, its camera and its units).
    class SceneInfo
    {
    public:
        uint8_t _00[0x08];
        int32_t mBaseRoom; ///< +0x08, the base room (0xA4 the ventilation shaft)
        uint8_t _0C[0x9914 - 0x0C];
        uint32_t mEventRoom; ///< +0x9914, what sEventScript::checkItem* are given with the item (the room's scripts)
    };
    static_assert(offsetof(SceneInfo, mBaseRoom) == 0x08);
    static_assert(offsetof(SceneInfo, mEventRoom) == 0x9914);
}
