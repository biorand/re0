#pragma once

// prog\game\gui\dialog\sDialog.cpp

#include "game/gui/dialog/uGUIDialog.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The message box: one at a time, opened by group and message id (see the Co-op-Steam-Invites wiki page).
    class sDialog
    {
    public:
        /// Closes the box.
        /// @address 0x5A7130
        void closeDialog();

        /// 0 waiting, 1 Yes / OK, 2 No, 3 replaced, 4 nothing open.
        /// @address 0x5A74D0
        int getSelectMessageResult();

        /// Opens message (group, id): type 1 a status box, closed after seconds (0 stays).
        /// @address 0x5A77F0
        bool openMessageDialog(int group, int id, int type, float seconds, int priority, uint8_t flag);

        /// Opens message (group, id) as a Yes / No question.
        /// @address 0x5A78F0
        bool openSelectYesNoDialog(int group, int id, uint8_t defaultNo, int priority, uint8_t flag);

        uint8_t _00[0x20];
        uGUIDialog* mpGui; ///< +0x20

        /// The message box.
        /// @address 0xDCBEA0
        static inline sDialog*& m_instance = interop::ref<sDialog*>(0xDCBEA0);
    };
    static_assert(offsetof(sDialog, mpGui) == 0x20);
}
