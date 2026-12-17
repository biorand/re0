// MT Framework's renderer (see the header).

#include "mt/sRender.h"

namespace mt
{
    void sRender::setFullScreen(bool on) { interop::call<0x724560, &sRender::setFullScreen>(this, on); }
}
