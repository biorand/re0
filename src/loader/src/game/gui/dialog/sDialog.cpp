// prog\game\gui\dialog\sDialog.cpp

#include "game/gui/dialog/sDialog.h"

namespace game::gui
{
    void sDialog::closeDialog() { interop::call<0x5A7130, &sDialog::closeDialog>(this); }

    int sDialog::getSelectMessageResult() { return interop::call<0x5A74D0, &sDialog::getSelectMessageResult>(this); }

    bool sDialog::openMessageDialog(int group, int id, int type, float seconds, int priority, uint8_t flag) { return interop::call<0x5A77F0, &sDialog::openMessageDialog>(this, group, id, type, seconds, priority, flag); }

    bool sDialog::openSelectYesNoDialog(int group, int id, uint8_t defaultNo, int priority, uint8_t flag) { return interop::call<0x5A78F0, &sDialog::openSelectYesNoDialog>(this, group, id, defaultNo, priority, flag); }
}
