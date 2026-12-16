#pragma once

// prog\game\extra\sExtraData.cpp: the path is a guess (the class is game::extra::sExtraData).

#include "interop/interop.h"

namespace game::extra
{
    /// The extras' data (cGameSystem<sExtraData>, 0xDCC008).
    class sExtraData
    {
    public:
        /// Called once a save of a slot below 20 succeeded, right after sSaveManager::mSlot was set to it
        /// (cSaveManager::execSave, 0x61312E, its only caller); it goes through the extras' 0x3B entries. Our name.
        /// @address 0x586E50
        void onGameSaved();
    };
}
