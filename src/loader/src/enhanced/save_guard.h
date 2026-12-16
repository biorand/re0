#pragma once

// The blank-mirror guard (follow-ups, 16 Dec 2026). The game writes data0.bin whole (0x8B3280), from its own copy
// of the file: cSaveManager's header and the mirror of the 20 slots, which only a read of the whole file fills (op
// 5, cSaveManager::load: the title's boot read, Load Game, the co-op typewriter's read). A process that never read
// the file (a test process that started a new game straight from the title, a co-op guest that joined before its
// title read it) has a blank copy, and a whole-file write from it replaces every slot of the file with "No Data"
// and its system data with this game's. The loader's save write hook (itembox.cpp) refuses such a write unless
// there is no file to lose. After a read, or a write that made the file, the copy is the file's.
//
// Independent of the game process (test/itembox_test.cpp).

#include <cstdint>

namespace enhanced::saveguard
{
    // cSaveManager's op that reads the whole file into the mirror.
    inline constexpr int32_t kLoadOp = 5;

    // A read of data0.bin `size` bytes long, during op `op`: true when it filled the mirror.
    inline bool ReadFillsMirror(int32_t op, uint32_t size) { return op == kLoadOp && size > 0; }

    enum class Verdict : uint8_t
    {
        Write,  // the copy is the file's, or there is no file to lose
        Refuse, // this game never read the file and the file exists (or that can't be told): it would be replaced
    };

    // fileExists: 1 the storage has data0.bin, 0 it hasn't, -1 unknown.
    inline Verdict Decide(bool mirrorRead, int fileExists)
    {
        return mirrorRead || fileExists == 0 ? Verdict::Write : Verdict::Refuse;
    }
}
