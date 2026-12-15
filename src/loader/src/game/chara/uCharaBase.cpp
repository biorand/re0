// prog\game\chara\uCharaBase.cpp

#include "game/chara/uCharaBase.h"

namespace game
{
    bool uCharaBase::motionEnded(int layer) { return interop::call<0x41EFD0, &uCharaBase::motionEnded>(this, layer); }

    uint8_t uCharaBase::alive() { return interop::call<0x521A00, &uCharaBase::alive>(this); }

    void uCharaBase::setMotion(uint32_t packed, uint32_t flags, float interp, float start) { interop::call<0x521AC0, &uCharaBase::setMotion>(this, packed, flags, interp, start); }

    void uCharaBase::setMotionLayer(uint32_t layer, uint32_t packed, uint32_t flags, float interp, float start) { interop::call<0x521B00, &uCharaBase::setMotionLayer>(this, layer, packed, flags, interp, start); }

    uint32_t uCharaBase::shapeOverlap(void* shape) { return interop::call<0x521D20, &uCharaBase::shapeOverlap>(this, shape); }

    uint32_t uCharaBase::charId() { return interop::call<0x522AF0, &uCharaBase::charId>(this); }

    cScene* uCharaBase::getScene() { return interop::call<0x526490, &uCharaBase::getScene>(this); }

    const float* uCharaBase::stageSphere(uint32_t i) { return interop::call<0x5264A0, &uCharaBase::stageSphere>(this, i); }

    void uCharaBase::collisionMove(float* move) { interop::call<0x526DB0, &uCharaBase::collisionMove>(this, move); }

    bool uCharaBase::pushOut(float* move) { return interop::call<0x528760, &uCharaBase::pushOut>(this, move); }

    void uCharaBase::clearCollision(uint32_t bits) { interop::call<0x528EC0, &uCharaBase::clearCollision>(this, bits); }

    void uCharaBase::setCollision(uint32_t bits) { interop::call<0x528EE0, &uCharaBase::setCollision>(this, bits); }

    void uCharaBase::setYaw(float yaw) { interop::call<0x71AC90, &uCharaBase::setYaw>(this, yaw); }
}
