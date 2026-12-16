// prog\game\room\phase\cRoomPhaseExit.cpp: the path is a guess (see the header).

#include "game/room/phase/cRoomPhaseExit.h"

namespace game::room
{
    void cRoomPhaseExit::move(cRoomPhaseManager* manager) { interop::call<0x608820, &cRoomPhaseExit::move>(this, manager); }
}
