#pragma once

// cSaveManager: the exe has no path for it; the folder is a guess (prog\game\save\, as gui\save\uGUISave).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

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

        /// Applies the system data read from the file (mFileHeader + 8, copied to mSystem + 8) to the game: the options
        /// (sGameConfig::inputSaveData: control type, vibration, volumes, brightness...), a text-language fix-up and
        /// sExtraData's unlocks. The title's read (op 5 type 0x15) and the 0x18 load call it; a 0x16 read doesn't.
        /// @address 0x612910
        void applySystemData();
        /// Its calls: execCreate (a new file), execLoad (types 0x15, 0x18), setDefaultData.
        static constexpr uintptr_t kApplySystemDataCalls[] = {0x612B4F, 0x612F76, 0x61302D, 0x6135DC};
        static constexpr uintptr_t kApplySystemData = 0x612910;

        /// Requests op 1, a new, empty save file (slot 0x15), when no op runs: what the title's "Create save data?" Yes
        /// does (0x613BE0 from 0x5EAB06). False while another op runs. (Our name: the exe has none.)
        /// @address 0x612A50
        bool create();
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

        /// Op 5's step (the save dispatch 0x6133D0 calls it for op 5 at 0x6133F8): reads the file into the mirror, then
        /// applies or copies it by type (see load). Ends with mStep 0 (the next call clears mOp). __fastcall, as
        /// execCreate. (Our name, as execCreate / execSave: the symbols have none for it.)
        /// @address 0x612E30
        void execLoad();

        /// Op 5: reads the save file into the mirror (+0x23A718: its header, then the 20 slots), then by type: a slot
        /// (0..0x13) or all of them (0x15 with the options, 0x18) applied to the game, or 0x16 only copied to the 20
        /// records (+0xC8), nothing applied (what the save screen's slot list shows). False while another op runs.
        /// @address 0x613390
        bool load(int type);

        /// Starts op 3 (a save) of 	ype (a slot 0..0x13, the options 0x15, all slots 0x18) with the store mode
        /// (the options list passes 0: sSaveManager::save 0x613CB0 jumps here). False while another op runs.
        /// @address 0x6134C0
        bool save(int type, int storeMode);

        /// Captures the game into slot's mirror record (execSave's only callers: 0x6131E1, 0x6131F9).
        /// @address 0x6136D0
        void storeGameData(int slot);

        /// The SteamID in the file header's owner field (mFileHeader +0xA0, what 0x612600 compares): 0 while no save file
        /// was read or made in this process (execSave then ends with result 5).
        uint64_t fileOwner() const
        {
            uint64_t owner;
            std::memcpy(&owner, mFileHeader + 0xA0, sizeof(owner));
            return owner;
        }

        uint8_t _00[0x04];
        int32_t mOp;     ///< +0x04, the op running (0 none).
        int32_t mStep;   ///< +0x08, its step (0 when none runs).
        int32_t mResult; ///< +0x0C, the op's result (5 refused).
        int32_t mSlot;   ///< +0x10, the op's slot.
        int32_t mStoreMode; ///< +0x14, save's store mode (load sets 0).

        /// +0x18, the system data (the file header's live copy): options (sSystem, 0x545360) and sGameInfo's
        /// records (0x5871F0) from +0x20, the owner's SteamID at +0xA0 of it (+0xB8). The title's read fills it
        /// (applySystemData 0x612910 copies mFileHeader + 8 here); the system data save (execSave type 0x15,
        /// 0x6139F0) rebuilds it from the game and copies it to mFileHeader + 8, then sets the owner here (0x6126E0).
        uint8_t mSystem[0xB0];
        uint8_t mRecords[20][kRecordSize]; ///< +0xC8
        uint8_t _23A708[0x10];
        /// +0x23A718, the save file's header as on disk (the read fills it; execSave checks its owner +0xA0 with
        /// 0x612600, copies mSystem's first dword here and writes the file from here on, 0x8B3280).
        uint8_t mFileHeader[0xB0];
        uint8_t mMirror[20][kRecordSize]; ///< +0x23A7C8, the file's slots as they are on disk.
        uint8_t _474E08[0xB8];            // the tail, to the end of the object
    };
    static_assert(offsetof(cSaveManager, mOp) == 0x04);
    static_assert(offsetof(cSaveManager, mStep) == 0x08);
    static_assert(offsetof(cSaveManager, mResult) == 0x0C);
    static_assert(offsetof(cSaveManager, mSlot) == 0x10);
    static_assert(offsetof(cSaveManager, mStoreMode) == 0x14);
    static_assert(offsetof(cSaveManager, mSystem) == 0x18);
    static_assert(offsetof(cSaveManager, mRecords) == 0xC8);
    static_assert(offsetof(cSaveManager, mFileHeader) == 0x23A718);
    static_assert(offsetof(cSaveManager, _23A708) == 0xC8 + 20 * cSaveManager::kRecordSize);
    static_assert(offsetof(cSaveManager, mMirror) == 0x23A7C8);
    static_assert(sizeof(cSaveManager) == 0x474EC0);
}
