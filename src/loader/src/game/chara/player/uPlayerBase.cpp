// prog\game\chara\player\uPlayerBase.cpp

#include "game/chara/player/uPlayerBase.h"

namespace game::chara
{
    void uPlayerBase::animSet(uint32_t motion, uint32_t flags, float interp, float start) { interop::call<0x509730, &uPlayerBase::animSet>(this, motion, flags, interp, start); }

    void uPlayerBase::updateCondition() { interop::call<0x50A710, &uPlayerBase::updateCondition>(this); }

    uint32_t uPlayerBase::checkCondition() { return interop::call<0x50A810, &uPlayerBase::checkCondition>(this); }

    void uPlayerBase::dispWeapon() { interop::call<0x50D670, &uPlayerBase::dispWeapon>(this); }

    void uPlayerBase::equipFireBottle() { interop::call<0x50D6E0, &uPlayerBase::equipFireBottle>(this); }

    void uPlayerBase::equipWeapon(uint32_t weapon) { interop::call<0x50D870, &uPlayerBase::equipWeapon>(this, weapon); }

    uint32_t uPlayerBase::getWeaponNo() const { return interop::call<0x50F740, &uPlayerBase::getWeaponNo>(this); }

    void uPlayerBase::offPlayerFlag(uint32_t bits) { interop::call<0x512050, &uPlayerBase::offPlayerFlag>(this, bits); }

    uint32_t uPlayerBase::onHit(void* attacker, float* hitPos, uint32_t group, uint32_t index, uint32_t extra) { return interop::call<0x512570, &uPlayerBase::onHit>(this, attacker, hitPos, group, index, extra); }

    void uPlayerBase::resetWeaponAnim() { interop::call<0x516630, &uPlayerBase::resetWeaponAnim>(this); }

    void uPlayerBase::setLeverFlag(uint32_t phase) { interop::call<0x517340, &uPlayerBase::setLeverFlag>(this, phase); }
}
