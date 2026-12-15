// prog\game\gui\dialog\sDialog.cpp

#include "game/gui/dialog/sDialog.h"

namespace game
{
    void sDialog::close() { interop::call<0x5A7130, &sDialog::close>(this); }

    int sDialog::result() { return interop::call<0x5A74D0, &sDialog::result>(this); }

    bool sDialog::open(int group, int id, int type, float seconds, int priority, uint8_t flag) { return interop::call<0x5A77F0, &sDialog::open>(this, group, id, type, seconds, priority, flag); }

    bool sDialog::openYesNo(int group, int id, uint8_t defaultNo, int priority, uint8_t flag) { return interop::call<0x5A78F0, &sDialog::openYesNo>(this, group, id, defaultNo, priority, flag); }
}
