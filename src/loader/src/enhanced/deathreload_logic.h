#pragma once

// Reload the last save after a death (deathreload.cpp): the rules, without game code, so they are tested natively
// (deathreload_test.cpp).

#include <cstdint>

namespace enhanced::deathreload
{
    constexpr int kNoSlot = -1;
    constexpr int kSlots = 20;              // the save slots (0x15 is the options, 0x18 all slots)
    constexpr int kPhaseDead = 14;          // cRoomPhaseDead
    constexpr int kModeNewGame = 0;         // sGameInfo::mMode
    constexpr int kModeLoad = 1;
    constexpr uint8_t kSavePointNone = 0;   // a record's +0x04
    constexpr uint8_t kSavePointClear = 0x0C;

    inline bool ValidSlot(int slot)
    {
        return slot >= 0 && slot < kSlots;
    }

    // The slot this game was last saved to or loaded from. The game keeps one (sSaveManager::mSlot), but a new game
    // leaves the previous one in it, so the loader follows the game's starts and saves.
    class Tracker
    {
    public:
        // aInGameStart::init: a load (mode 1) is of the save manager's slot; any other start (new game, New Game from
        // a clear save, the Leech Hunter) has none until it is saved.
        void OnGameStart(int mode, int managerSlot)
        {
            int keepFor = mKeepFor;
            mKeepFor = kNoSlot;
            if (mode == kModeLoad && ValidSlot(keepFor) && managerSlot == keepFor)
                return; // the same game loaded again from a borrowed slot (KeepOnLoadOf): its slot stays
            mSlot = mode == kModeLoad && ValidSlot(managerSlot) ? managerSlot : kNoSlot;
        }

        // The next start, if it is a load of `borrowedSlot`, is this game loaded again from a capture that was put in a
        // borrowed slot (co-op's hand-back reload, review S6): the slot the game was saved to or loaded from stays.
        // Any other start uses its own slot as before; either way the next start ends this.
        void KeepOnLoadOf(int borrowedSlot) { mKeepFor = ValidSlot(borrowedSlot) ? borrowedSlot : kNoSlot; }

        // A save succeeded (only slots below 20 get here).
        void OnSaved(int slot)
        {
            if (ValidSlot(slot))
                mSlot = slot;
        }

        int Slot() const { return mSlot; }

    private:
        int mSlot = kNoSlot;
        int mKeepFor = kNoSlot;
    };

    // What cRoomPhaseExit does this frame.
    enum class ExitChoice
    {
        Game,   // the game's own (the title, or what else the exit goes to)
        Reload, // load the last slot instead
    };

    struct ExitState
    {
        bool overDeadPhase; // the exit was pushed over the dead phase: a game over, not GoReset or the ending
        bool toTitle;       // the exit goes to the title (0xDCC131 == 1, not the Leech Hunter)
        int slot;           // Tracker::Slot()
        bool blocked;       // something (co-op) says no
    };

    inline ExitChoice ChooseExit(const ExitState& s)
    {
        if (!s.overDeadPhase || !s.toTitle || s.blocked || !ValidSlot(s.slot))
            return ExitChoice::Game;
        return ExitChoice::Reload;
    }

    // Whether a slot's record (after op 5 read the file) can be continued: a save, not empty and not the clear save
    // (which the Load Game screen turns into a New Game).
    inline bool Continuable(uint8_t savePoint)
    {
        return savePoint != kSavePointNone && savePoint != kSavePointClear;
    }

    // The load, step by step (one step a frame, from cRoomPhaseExit::move or the test action).
    enum class Step
    {
        Idle,
        Requested, // waiting for the save manager to be free, then sSaveManager::load (op 5)
        Reading,   // op 5 runs
        Started,   // aInGameStart was asked for; the area changes
        Failed,    // the game's own exit goes on (the title)
    };

    // The save manager's state, as the load reads it.
    struct SaveState
    {
        bool busy;      // cSaveManager mOp or mStep not 0
        int result;     // mResult of the last op (0 ok)
        int managerSlot;
        uint8_t savePoint; // the slot's record +0x04 once read
    };

    // The next step while Reading: Reading until op 5 is over, then Started (the caller starts the game) or Failed.
    inline Step AfterRead(const SaveState& s, int slot)
    {
        if (s.busy)
            return Step::Reading;
        if (s.result != 0 || s.managerSlot != slot || !Continuable(s.savePoint))
            return Step::Failed;
        return Step::Started;
    }

    // How long a load may take before the game's own exit goes on (the title).
    constexpr uint64_t kTimeoutMs = 15000;
}
