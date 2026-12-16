// prog\game\sound\sBH0Sound.cpp: the path is a guess (see the header).

#include "game/sound/sBH0Sound.h"

namespace game::sound
{
    void sBH0Sound::DemoMasterVolReset(uint16_t frames) { interop::call<0x643B00, &sBH0Sound::DemoMasterVolReset>(this, frames); }
}
