// prog\game\chara\player\uPlayerBase.cpp

#include "game/chara/player/uPlayerBase.h"

namespace game
{
    void uPlayerBase::playMotion(uint32_t motion, uint32_t flags, float interp, float start) { interop::call<0x509730, &uPlayerBase::playMotion>(this, motion, flags, interp, start); }

    void uPlayerBase::setWeapon(uint32_t weapon) { interop::call<0x50D870, &uPlayerBase::setWeapon>(this, weapon); }

    void uPlayerBase::clearStatus(uint32_t bits) { interop::call<0x512050, &uPlayerBase::clearStatus>(this, bits); }

    uint32_t uPlayerBase::damage(void* attacker, float* hitPos, uint32_t group, uint32_t index, uint32_t extra) { return interop::call<0x512570, &uPlayerBase::damage>(this, attacker, hitPos, group, index, extra); }

    void uPlayerBase::setGrabPhase(uint32_t phase) { interop::call<0x517340, &uPlayerBase::setGrabPhase>(this, phase); }
}
