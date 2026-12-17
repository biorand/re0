// MT Framework's GUI unit (see the header).

#include "mt/uGUI.h"

#include "interop/interop.h"

namespace mt
{
    cGUIInstance* uGUI::duplicateInstance(cGUIInstance* inst) { return interop::call<0x8836C0, &uGUI::duplicateInstance>(this, inst); }
    uint8_t uGUI::isEndFlowAnimation(bool flag) { return interop::call<0x883BC0, &uGUI::isEndFlowAnimation>(this, flag); }
}
