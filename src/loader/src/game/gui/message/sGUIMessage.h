#pragma once

// prog\game\gui\message\sGUIMessage.cpp

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game
{
    /// A message group's resource: its texts by id.
    class rGUIMessage
    {
    public:
        uint8_t _00[0x88];
        uint32_t mCount; ///< +0x88
        uint8_t _8C[0x98 - 0x8C];
        const char** mpTexts; ///< +0x98
    };
    static_assert(offsetof(rGUIMessage, mCount) == 0x88);
    static_assert(offsetof(rGUIMessage, mpTexts) == 0x98);

    /// The in-game message (the room's start caption and the like).
    class uGUIInGameMessage
    {
    public:
        uint8_t _00[0x284];
        int32_t mPhase; ///< +0x284, 0 the text typing, 5 the full text held for mHoldLeft s, 6 / 7 closed.
        uint8_t _288[0x294 - 0x288];
        float mHoldLeft; ///< +0x294
        uint8_t _298[0x2AF - 0x298];
        uint8_t mAgain; ///< +0x2AF, 0: phase 5's end closes it.
    };
    static_assert(offsetof(uGUIInGameMessage, mPhase) == 0x284);
    static_assert(offsetof(uGUIInGameMessage, mHoldLeft) == 0x294);
    static_assert(offsetof(uGUIInGameMessage, mAgain) == 0x2AF);

    /// The game's messages: the loaded message groups and the in-game message.
    class sGUIMessage
    {
    public:
        static constexpr int kGroupCount = 19;

        uint8_t _00[0x158];
        rGUIMessage* mpGroups[kGroupCount]; ///< +0x158, by group (0x11 win\hd_saveload).
        int32_t mGroupRefs[kGroupCount];    ///< +0x1A4, 0: the group isn't loaded.
        uint8_t _1F0[0x3B0 - 0x1F0];
        uGUIInGameMessage* mpInGameMessage; ///< +0x3B0

        /// The game's messages.
        /// @address 0xE2DAA4
        static inline sGUIMessage*& instance = interop::ref<sGUIMessage*>(0xE2DAA4);
    };
    static_assert(offsetof(sGUIMessage, mpGroups) == 0x158);
    static_assert(offsetof(sGUIMessage, mGroupRefs) == 0x1A4);
    static_assert(offsetof(sGUIMessage, mpInGameMessage) == 0x3B0);
}
