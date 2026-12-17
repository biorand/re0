// MT Framework's keyboard (see the header).

#include "mt/sKeyboard.h"

namespace mt
{
    void sKeyboard::move() { interop::call<0x807A40, &sKeyboard::move>(this); }
}
