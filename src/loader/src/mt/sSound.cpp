// sSound: the name is a guess (see the header).

#include "mt/sSound.h"

namespace mt
{
    void sSound::refreshBgm() { interop::call<0x643490, &sSound::refreshBgm>(this); }

    void sSound::playSe(const float* pos, uint32_t se, uint32_t volume, uint32_t flags) { interop::call<0x644740, &sSound::playSe>(this, pos, se, volume, flags); }
}
