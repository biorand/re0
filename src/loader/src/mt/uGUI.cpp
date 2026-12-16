// MT Framework's GUI unit (see the header).

#include "mt/uGUI.h"

#include "interop/interop.h"

namespace mt
{
    cGUIInstance* uGUI::duplicateInstance(cGUIInstance* inst) { return interop::call<0x8836C0, &uGUI::duplicateInstance>(this, inst); }
}
