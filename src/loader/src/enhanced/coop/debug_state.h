// EnhancedDebugState: the co-op state as one plain struct that dinput8.dll exports by name, so an
// external reader (tools/re0-inspect, ReadProcessMemory) can show it without the game's help, also while
// the game thread hangs. Written on the game thread every frame; nothing reads it inside the game.
// The layout is fixed (re0-inspect reads it by offset): change kDebugStateVersion with it.

#pragma once

#include <cstdint>

namespace enhanced::coop
{
    constexpr uint32_t kDebugStateVersion = 5;

    struct DebugStateData
    {
        char magic[8];            // 0x00 "ENDBG01"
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
        // Version 2 (#176, invites; written every frame, co-op on or not):
        int32_t inviteStage;      // 0xE0 invite::GuestStage (0 idle, 1 entering, 2 asking, 3 connecting, 4 connected)
        int32_t runtimeSession;   // 0xE4 0 none, 1 armed (network only), 2 live
        int32_t frozen;           // 0xE8 the join freeze is on
        uint32_t freezeSerial;    // 0xEC the last JoinHold serial
        uint64_t ownLobby;        // 0xF0 our own lobby (lobby=local: the id a test feeds to the other game's CoopTest 9)
        int32_t invitesOn;        // 0xF8 0 off, 1 on (no lobby yet), 2 on with our lobby open
        int32_t box;              // 0xFC our message box (invite::Box)
        // Version 3 (16 Dec 2026, hold to swap and the spectating label; swap.h): what the overlay draws, as drawn.
        char label[48];           // 0x100 the top-centre label ("Spectating <name>"; "" none)
        float labelAlpha;         // 0x130 its alpha now (the pulse times the fade)
        int32_t swapHold;         // 0x134 the button: swap::Hold::Stage (0 idle, 1 down, 2 requesting, 3 waiting, 4 spent)
        int32_t swapStage;        // 0x138 the handshake: swap::Stage (0 idle, 1 host asked, 2 guest ready)
        uint32_t swaps;           // 0x13C swaps done since the start
        char swapLocal[48];       // 0x140 the indicator's line for this player's request ("" none)
        float swapLocalAlpha;     // 0x170
        char swapRemote[48];      // 0x174 the indicator's line for the other player's request
        float swapRemoteAlpha;    // 0x1A4
        int32_t lastRefusal;      // 0x1A8 the last swap refusal shown (swap::Refusal), 0 none
        int32_t character;        // 0x1AC the character this PC plays now (1 Rebecca, 2 Billy)
        // Version 4 (16 Dec 2026, the label kept up while spectating): what decided the label this frame.
        int32_t labelInputs;      // 0x1B0 bits (swap::LabelInputs): 1 a session, 2 the story roles: spectate, 4 the watch,
                                  //       8 a story session, 16 the label wanted, 32 the flags' roles: spectate
        // Version 5 (17 Dec 2026, spectating across rooms; spectate.h Away).
        int32_t awayMode;         // 0x1B4 spectate::AwayMode (0 off, 1 camera, 2 follow, 3 return)
        int32_t awayRoom;         // 0x1B8 the room our character was left in while away (SceneInfo +0x0C), -1 none
        int32_t spectateCalled;   // 0x1BC SpectateStart is on
    };
    static_assert(sizeof(DebugStateData) == 0x1C0);

    DebugStateData& DebugState();
}
