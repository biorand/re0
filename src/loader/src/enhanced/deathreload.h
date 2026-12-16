#pragma once

#include <cstddef>

namespace enhanced
{
    // Reload the last save after a death (deathreload.cpp). Needs decrypted game code.
    void InstallDeathReload();
    bool DeathReloadInstalled();

    // The per-frame step (from sGamePause::move, pausemenu.cpp): a load in progress goes on.
    void DeathReloadFrame();

    // Something that may forbid the reload (co-op: a session with another player), asked when a game over leaves the
    // game: returns why not, or nullptr. The reload is single-player until co-op sets one.
    using DeathReloadBlocker = const char* (*)();
    void SetDeathReloadBlocker(DeathReloadBlocker blocker);

    // Bot LoaderTest (debug action 21, answered on the pipe thread, which reads no game memory: op 0 returns the report
    // the game thread made last frame, ops 2 and 3 are requests the next frame takes). op 0: a report; 2: load slot
    // `arg` from the title through the reload's path (as Load Game, with no screen); 3: forget the tracked slot (as a
    // new game).
    // Returns false (Rejected) with the reason in message.
    bool DeathReloadTest(int op, int arg, char* message, size_t size);

    // The pause menu's state, for the report (pausemenu.cpp; game thread).
    void PauseMenuReport(char* out, size_t size);
}
