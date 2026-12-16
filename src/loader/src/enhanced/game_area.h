#pragma once

// Which of the game's areas runs: the title, the game's start or the game. In a game, the room's own area (aRoomTr02
// and the like) is on the stack above aGame, so the stack is searched (as debugmenu.cpp's save check does).

#include "game/area/aGame.h"
#include "game/area/aInGameStart.h"
#include "game/area/aTitle.h"
#include "mt/sArea.h"

#include <cstdint>

namespace enhanced
{
    // The vtable of the last of aTitle, aInGameStart and aGame on the area stack, or 0.
    inline uintptr_t GameAreaVtable()
    {
        auto areas = mt::sArea::mpInstance;
        if (areas == nullptr || areas->mCount > 8)
            return 0;
        uintptr_t found = 0;
        for (uint32_t i = 0; i < areas->mCount; i++)
        {
            void* area = areas->mpAreas[i];
            uintptr_t vt = area != nullptr ? *static_cast<uintptr_t*>(area) : 0;
            if (vt == game::area::aGame::kVtable || vt == game::area::aInGameStart::kVtable || vt == game::area::aTitle::kVtable)
                found = vt;
        }
        return found;
    }
}
