#pragma once

// sSaveManager: the exe has no path for it; the folder is a guess (prog\game\save\, as gui\save\uGUISave).

#include "game/save/cSaveManager.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::save
{
    /// Saving and loading the game.
    class sSaveManager
    {
    public:
        uint8_t _00[0x20];
        cSaveManager* mpSave; ///< +0x20
        /// +0x24, the slot applyGameData (0x613C90) loads, and that a loaded game's start (aInGameStart mode 1,
        /// 0x405460) applies again.
        int32_t mSlot;
        uint8_t mSavePoint; ///< +0x28, the save point the Save Game list is for (0x0C: the clear save).

        /// Saving and loading.
        /// @address 0xDCC018
        static inline sSaveManager*& m_instance = interop::ref<sSaveManager*>(0xDCC018);
    };
    static_assert(offsetof(sSaveManager, mpSave) == 0x20);
    static_assert(offsetof(sSaveManager, mSlot) == 0x24);
    static_assert(offsetof(sSaveManager, mSavePoint) == 0x28);
}
