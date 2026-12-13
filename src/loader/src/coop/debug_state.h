// BiorandDebugState: the co-op state as one plain struct that dinput8.dll exports by name, so an
// external reader (tools/re0-inspect, ReadProcessMemory) can show it without the game's help, also while
// the game thread hangs. Written on the game thread every frame; nothing reads it inside the game.
// The layout is fixed (re0-inspect reads it by offset): change kDebugStateVersion with it.

#pragma once

#include <cstdint>

namespace biorand::coop
{
    constexpr uint32_t kDebugStateVersion = 1;

    struct DebugStateData
    {
        char magic[8];            // 0x00 "BRDBG01"
        uint32_t version;         // 0x08
        uint32_t frame;           // 0x0C late frames since the start
        int32_t netState;         // 0x10 net::State (0 off, 1 listening, 2 connecting, 3 connected, 4 timed out)
        uint32_t connections;     // 0x14 net::ConnectionCount()
        float rttMs;              // 0x18
        int32_t joinState;        // 0x1C sync_glue Join (0 Idle, 1 WaitSave, 2 ToTitle, 3 Loading, 4 Synced)
        int32_t storyOn;          // 0x20
        int32_t spectating;       // 0x24
        int32_t barrierStage;     // 0x28 story::BarrierStage
        int32_t eventKind;        // 0x2C the barrier's event: kind and id (Demo / Movie number)
        int32_t eventId;          // 0x30
        int32_t newGame;          // 0x34 the new-game follow state (sync_glue NewGameFollow)
        int32_t menuState;        // 0x38 M16: 0 no menu, 1 inventory/map paused, 2 running (not paused), 3 closing (an interrupt)
        int32_t enemyInbox;       // 0x3C M16: enemy messages waiting in the inbox
        char status[160];         // 0x40 the status line
    };
    static_assert(sizeof(DebugStateData) == 0xE0);

    DebugStateData& DebugState();
}
