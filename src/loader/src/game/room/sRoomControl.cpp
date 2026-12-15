// prog\game\room\sRoomControl.cpp

#include "game/room/sRoomControl.h"

namespace game
{
    uint32_t sRoomControl::startCamera() { return interop::call<0x60E290, &sRoomControl::startCamera>(this); }

    bool sRoomControl::startCaption() { return interop::call<0x60F710, &sRoomControl::startCaption>(this); }

    void sRoomControl::requestPhase(int phase) { interop::call<0x610E00, &sRoomControl::requestPhase>(this, phase); }
}
