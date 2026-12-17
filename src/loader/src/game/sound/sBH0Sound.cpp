// prog\game\sound\sBH0Sound.cpp: the path is a guess (see the header).

#include "game/sound/sBH0Sound.h"

namespace game::sound
{
    void sBH0Sound::BgmPlay() { interop::call<0x643490, &sBH0Sound::BgmPlay>(this); }
    void sBH0Sound::DemoMasterVolReset(uint16_t frames) { interop::call<0x643B00, &sBH0Sound::DemoMasterVolReset>(this, frames); }
    void sBH0Sound::FXReq3D(const float* pos, uint32_t se, uint32_t volume, uint32_t flags) { interop::call<0x644740, &sBH0Sound::FXReq3D>(this, pos, se, volume, flags); }
    void sBH0Sound::FXReq(uint32_t se, uint8_t a, uint8_t b, uint8_t c) { interop::call<0x644940, &sBH0Sound::FXReq>(this, se, a, b, c); }
}
