#pragma once

// cSaveManager: the exe has no path for it; the folder is a guess (prog\game\save\, as gui\save\uGUISave).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::save
{
    /// The save file: 20 save records and a mirror of the file's 20 slots, and the ops that read and write it, one
    /// at a time from its dispatch 0x6133D0 (see the Co-op wiki page, M2 and M11). sSaveManager::mpSave.
    class cSaveManager
    {
    public:
        /// A save record's size.
        static constexpr size_t kRecordSize = 0x1C850;

        /// Applies slot's record from the mirror to the game (what the title's Load Game does after reading the
        /// file).
        /// @address 0x6127D0
        void applyGameData(int slot);

        /// Op 1: a new, empty save file (all 20 slots blank). __fastcall with this in ecx, which is __thiscall
        /// without arguments.
        /// @address 0x612AD0
        void execCreate();

        /// Op 2: deletes the save file (ISteamRemoteStorage FileDelete). __fastcall, as execCreate.
        /// @address 0x612C40
        void execDestroy();

        /// Ops 3 and 4: writes a slot, a copy, the options (0x15) or all slots (0x18) to the file, while the
        /// file's owner (+0xA0 / +0xA4) is this Steam user (0x612600; else mResult 5). __fastcall, as execCreate.
        /// @address 0x613080
        void execSave();

        /// Captures the game into slot's mirror record (execSave's only callers: 0x6131E1, 0x6131F9).
        /// @address 0x6136D0
        void storeGameData(int slot);

        uint8_t _00[0x04];
        int32_t mOp;     ///< +0x04, the op running (0 none).
        int32_t mStep;   ///< +0x08, its step (0 when none runs).
        int32_t mResult; ///< +0x0C, the op's result (5 refused).
        int32_t mSlot;   ///< +0x10, the op's slot.
        uint8_t _14[0xC8 - 0x14];
        uint8_t mRecords[20][kRecordSize]; ///< +0xC8
        uint8_t _23A708[0x23A7C8 - 0x23A708];
        uint8_t mMirror[20][kRecordSize]; ///< +0x23A7C8, the file's slots as they are on disk.
        uint8_t _474E08[0xB8];            // the tail, to the end of the object
    };
    static_assert(offsetof(cSaveManager, mOp) == 0x04);
    static_assert(offsetof(cSaveManager, mStep) == 0x08);
    static_assert(offsetof(cSaveManager, mResult) == 0x0C);
    static_assert(offsetof(cSaveManager, mSlot) == 0x10);
    static_assert(offsetof(cSaveManager, mRecords) == 0xC8);
    static_assert(offsetof(cSaveManager, _23A708) == 0xC8 + 20 * cSaveManager::kRecordSize);
    static_assert(offsetof(cSaveManager, mMirror) == 0x23A7C8);
    static_assert(sizeof(cSaveManager) == 0x474EC0);
}
