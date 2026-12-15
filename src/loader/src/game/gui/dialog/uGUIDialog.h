#pragma once

// prog\game\gui\dialog\uGUIDialog.cpp

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The message box's text unit.
    class uGUIDialogMessage
    {
    public:
        /// Its text: caches the (group, id) it shows.
        struct Text
        {
            uint8_t _00[0x1A4];
            int32_t mGroup; ///< +0x1A4
            int32_t mId;    ///< +0x1A8, -1 makes it read the message again.
        };

        uint8_t _00[0x260];
        Text* mpText; ///< +0x260
    };
    static_assert(offsetof(uGUIDialogMessage::Text, mGroup) == 0x1A4);
    static_assert(offsetof(uGUIDialogMessage::Text, mId) == 0x1A8);
    static_assert(offsetof(uGUIDialogMessage, mpText) == 0x260);

    /// The message box's GUI unit (sDialog opens it).
    class uGUIDialog
    {
    public:
        uint8_t _00[0x280];
        uint8_t mOpen; ///< +0x280
        uint8_t _281[0x290 - 0x281];
        int32_t mGroup; ///< +0x290, the message group.
        int32_t mId;    ///< +0x294, the message id.
        uint8_t _298[0x29C - 0x298];
        uGUIDialogMessage* mpMessage; ///< +0x29C
    };
    static_assert(offsetof(uGUIDialog, mOpen) == 0x280);
    static_assert(offsetof(uGUIDialog, mGroup) == 0x290);
    static_assert(offsetof(uGUIDialog, mId) == 0x294);
    static_assert(offsetof(uGUIDialog, mpMessage) == 0x29C);
}
