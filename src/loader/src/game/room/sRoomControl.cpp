// prog\game\room\sRoomControl.cpp

#include "game/room/sRoomControl.h"

namespace game::room
{
    uint32_t sRoomControl::loadCutAfter() { return interop::call<0x60E290, &sRoomControl::loadCutAfter>(this); }

    bool sRoomControl::loadRoomFirstInit() { return interop::call<0x60F710, &sRoomControl::loadRoomFirstInit>(this); }

    void sRoomControl::pushPhase(int phase) { interop::call<0x610E00, &sRoomControl::pushPhase>(this, phase); }

    void sRoomControl::startCharaChangeFilterBlur() { interop::call<0x6110A0, &sRoomControl::startCharaChangeFilterBlur>(this); }

    void sRoomControl::startCharaChangeFilterFadeIn(float hold) { interop::call<0x611170, &sRoomControl::startCharaChangeFilterFadeIn>(this, hold); }
}
