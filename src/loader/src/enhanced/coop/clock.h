#pragma once

// The 32-bit millisecond clock of the co-op state machines (coop.cpp, story_glue.cpp, enemy_glue.cpp:
// NowMs). Deadlines and "since" times on it are compared with wrapping differences,
// static_cast<int32_t>(deadline - now) > 0, and many start at 0 for "never" or "none".
//
// Second PC acceptance (16 Dec 2026): it was the performance counter's milliseconds since the PC
// started, cut to 32 bits. After 24.8 days of uptime (2^31 ms; ted-inspiron had 38) a 0 deadline
// reads as up to 24.8 days in the future: `s_dropReplaysUntil` (0, the test switch's "off") dropped
// every one of the other player's trigger replays, and the guest went on to the direct playback of
// tr0f T6, whose tail ran T0's GameOver at Billy's join. Now the clock counts from the first reading
// in the process, starting at kClockStartMs: never 0, a "never" of 0 is long ago, and a 0 deadline is
// in the past, for the first 21 days of a game's run, however long the PC has been up.

#include <cstdint>

namespace enhanced::coop
{
    // 2^28 ms, about 3.1 days: as on a PC up for three days (what every test before ran on).
    constexpr uint32_t kClockStartMs = 0x10000000;

    // The co-op clock for a reading `absMs` of a monotonic millisecond counter whose first reading in
    // this process was `firstMs`.
    constexpr uint32_t ClockMs(uint64_t absMs, uint64_t firstMs)
    {
        return kClockStartMs + static_cast<uint32_t>(absMs - firstMs);
    }

    // The co-op clock now (coop.cpp: the performance counter).
    uint32_t CoopClockMs();
}
