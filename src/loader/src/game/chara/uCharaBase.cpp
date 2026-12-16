// prog\game\chara\uCharaBase.cpp

#include "game/chara/uCharaBase.h"

namespace game::chara
{
    bool uCharaBase::motionEnded(int layer) { return interop::call<0x41EFD0, &uCharaBase::motionEnded>(this, layer); }

    uint8_t uCharaBase::animIsPlaying() { return interop::call<0x521A00, &uCharaBase::animIsPlaying>(this); }

    void uCharaBase::animSet(uint32_t packed, uint32_t flags, float interp, float start) { interop::call<0x521AC0, &uCharaBase::animSet>(this, packed, flags, interp, start); }

    void uCharaBase::animSetType(uint32_t layer, uint32_t packed, uint32_t flags, float interp, float start) { interop::call<0x521B00, &uCharaBase::animSetType>(this, layer, packed, flags, interp, start); }

    void uCharaBase::animSetSpeed(float speed) { interop::call<0x521B90, &uCharaBase::animSetSpeed>(this, speed); }

    uint32_t uCharaBase::checkObjAtari(void* shape) { return interop::call<0x521D20, &uCharaBase::checkObjAtari>(this, shape); }

    uint32_t uCharaBase::getCharaID() { return interop::call<0x522AF0, &uCharaBase::getCharaID>(this); }

    void* uCharaBase::getEffectProvider() { return interop::call<0x522D20, &uCharaBase::getEffectProvider>(this); }

    scene::SceneInfo* uCharaBase::getScene() { return interop::call<0x526490, &uCharaBase::getScene>(this); }

    const float* uCharaBase::getScrAtari(uint32_t i) { return interop::call<0x5264A0, &uCharaBase::getScrAtari>(this, i); }

    void uCharaBase::moveCommon(float* move) { interop::call<0x526DB0, &uCharaBase::moveCommon>(this, move); }

    bool uCharaBase::pushOut(float* move) { return interop::call<0x528760, &uCharaBase::pushOut>(this, move); }

    void uCharaBase::offCommonFlag(uint32_t bits) { interop::call<0x528EC0, &uCharaBase::offCommonFlag>(this, bits); }

    void uCharaBase::onCommonFlag(uint32_t bits) { interop::call<0x528EE0, &uCharaBase::onCommonFlag>(this, bits); }

    void uCharaBase::setAngle(float yaw) { interop::call<0x71AC90, &uCharaBase::setAngle>(this, yaw); }
}
