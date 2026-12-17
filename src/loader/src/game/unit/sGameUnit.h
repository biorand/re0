#pragma once

// sGameUnit: the exe has no path for it; the folder is a guess, next to prog\game\unit\uGameModel.cpp.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::unit
{
    /// Runs the units: 32 move lines a frame (vtable +0x24, 0x652BE0, skips the lines a pause mode stops). Menus
    /// don't stop the main loop; they turn pause modes on (see the Co-op wiki page, M16).
    /// @address vtable 0xCF3BE0
    class sGameUnit
    {
    public:
        /// One move line: its units and whether they move this frame.
        struct Line
        {
            /// +0x00, 0x2 no move (sUnit::moveAfter 0x7279E0 skips the line), 0x4 cleared by a pause mode's second
            /// mask. setPauseType sets 0x2 from mNoMoveLines.
            uint32_t mFlags;
            uint8_t _04[0x18 - 0x04];
        };
        static constexpr uint32_t kLineNoMove = 0x2;
        /// The move line of every chara: players, enemies, uEnemy3bRebecca (uCharaBase vtable +0xD8, 0x8FB300, returns
        /// 9; sGameChara::create adds them on it).
        static constexpr int kCharaLine = 9;

        /// Whether pause mode `mode` is on.
        /// @address 0x652BC0
        bool isPauseType(int mode);

        /// Turns pause mode on or off. Mode 3 stops every move line but 30 (the join freeze); modes 7 and 8 are
        /// the inventory's and the map's.
        /// @address 0x652CE0
        void setPauseType(int mode, int on);

        /// MT Framework's sUnit::addBottom: adds unit at the end of move line `line` (the inventory's costume screen
        /// goes on line 22).
        /// @return not 0 (al) when it was added (0 for a null unit).
        /// @address 0x726EC0
        uint8_t addBottom(int line, void* unit, uint32_t arg3, uint32_t arg4);

        /// Whether the pause modes stop line `line` (its bit in mNoMoveLines).
        bool lineStopped(int line) const { return (mNoMoveLines >> line & 1) != 0; }

        /// Stops line `line` this frame and the next ones (hold), or gives it back to the pause modes. setPauseType
        /// writes every line's 0x2 from mNoMoveLines again, so a hold is set again each frame.
        void holdLine(int line, bool hold)
        {
            if (hold || lineStopped(line))
                mLines[line].mFlags |= kLineNoMove;
            else
                mLines[line].mFlags &= ~kLineNoMove;
        }

        uint8_t _00[0x28];
        Line mLines[32]; ///< +0x28
        uint8_t _328[0x33D8D0 - 0x328];
        uint32_t mPauseModes; ///< +0x33D8D0, the pause modes on (bit n = mode n).
        /// +0x33D8D4, the lines the pause modes stop (bit n = line n): the first masks (table 0xDB5EF0) of the modes
        /// that are on.
        uint32_t mNoMoveLines;

        /// A pause mode's masks: the move lines it stops (bit n = line n) and the draw mask.
        struct PauseMask
        {
            uint32_t mNoMove;
            uint32_t mNoDraw;
        };
        static constexpr int kPauseModes = 14;
        /// The pause modes' masks, by mode (setPauseType ORs those of the modes on into mNoMoveLines). 6 (the pause
        /// menu) 0x9FEFFF7E, 7 (the inventory) 0xBE00, 8 (the inventory and the map) 0x13800000.
        /// @address 0xDB5EF0
        static inline const PauseMask (&sPauseMasks)[kPauseModes] =
            interop::ref<const PauseMask[kPauseModes]>(0xDB5EF0);

        /// The units.
        /// @address 0xE2D434
        static inline sGameUnit*& mpInstance = interop::ref<sGameUnit*>(0xE2D434);
    };
    static_assert(sizeof(sGameUnit::Line) == 0x18);
    static_assert(offsetof(sGameUnit, mLines) == 0x28);
    static_assert(offsetof(sGameUnit, mPauseModes) == 0x33D8D0);
    static_assert(offsetof(sGameUnit, mNoMoveLines) == 0x33D8D4);
}
