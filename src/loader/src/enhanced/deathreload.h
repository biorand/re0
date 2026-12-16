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

    // Told what a game over's exit chose (co-op: the host tells the guest, whose title stays hidden until then):
    // `reloading` with the slot (0..19) when the reload starts; false when the game goes to its title instead (no slot,
    // blocked; slot -1 when none) or when that load failed (the title opens its menu then).
    using DeathReloadObserver = void (*)(bool reloading, int slot);
    void SetDeathReloadObserver(DeathReloadObserver observer);

    // While held, the title is kept hidden and without input, as during the reload (co-op: the guest while the host
    // reloads; the guest's game then follows the host's Load Game). Released, a title held at its menu opens it.
    void DeathReloadHoldTitle(bool hold);

    // The next game start, if it loads `borrowedSlot`, is this game loaded again from a capture put in that (borrowed)
    // slot: the tracked slot stays the game's own (co-op's hand-back reload). Game thread.
    void DeathReloadKeepSlotOnLoadOf(int borrowedSlot);

    // Bot LoaderTest (debug action 21, answered on the pipe thread, which reads no game memory: op 0 returns the report
    // the game thread made last frame, ops 2 and 3 are requests the next frame takes). op 0: a report; 2: load slot
    // `arg` from the title through the reload's path (as Load Game, with no screen); 3: forget the tracked slot (as a
    // new game).
    // Returns false (Rejected) with the reason in message.
    bool DeathReloadTest(int op, int arg, char* message, size_t size);

    // The pause menu's state, for the report (pausemenu.cpp; game thread).
    void PauseMenuReport(char* out, size_t size);
}
