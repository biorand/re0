#pragma once

// prog\game\chara\player\think\cPlayerThink.cpp

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    /// A player's think (the controlled player's reads the controls, the partner's is the AI).
    /// @address vtable 0xCCBBE8
    class cPlayerThink
    {
    public:
        /// The think's action (mSub). The linker merged it with other "+0xC" getters (the list names it
        /// MtMemoryStream::getLength); the Switch build calls it getAction.
        /// @address 0x4F9BE0
        int getAction();

        /// The think's status (mState); a shared "+8" getter (the list names it MtClipboardStream::getPosition); the
        /// Switch build calls it getStatus.
        /// @address 0x8FBD10
        int getStatus();

        uint8_t _00[0x08];
        int32_t mState; ///< +0x08, the think's state (getStatus).
        int32_t mSub;   ///< +0x0C, its sub-action (getAction).
    };
    static_assert(offsetof(cPlayerThink, mState) == 0x08);
    static_assert(offsetof(cPlayerThink, mSub) == 0x0C);
}
