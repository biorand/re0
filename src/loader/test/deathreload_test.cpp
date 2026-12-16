// Reload the last save after a death (src/enhanced/deathreload_logic.h): the tracked slot, the exit's choice and the
// load's steps.
#include "enhanced/deathreload_logic.h"

#include <cstdio>

using namespace enhanced::deathreload;

namespace
{
    int g_failures = 0;

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            std::fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, #expr);                                     \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (false)

    void TrackerFollowsStartsAndSaves()
    {
        Tracker t;
        CHECK(t.Slot() == kNoSlot);

        // A load: the save manager's slot.
        t.OnGameStart(kModeLoad, 4);
        CHECK(t.Slot() == 4);

        // A save elsewhere moves it.
        t.OnSaved(7);
        CHECK(t.Slot() == 7);

        // A new game keeps nothing, even though the save manager still holds the old slot.
        t.OnGameStart(kModeNewGame, 7);
        CHECK(t.Slot() == kNoSlot);

        // New Game from a clear save (2) and the Leech Hunter (3) neither.
        t.OnGameStart(2, 7);
        CHECK(t.Slot() == kNoSlot);
        t.OnGameStart(3, 7);
        CHECK(t.Slot() == kNoSlot);

        // Co-op's hand-back reload (review S6): the game loaded again from a capture in the borrowed spare slot 18
        // keeps the slot it was loaded from; the keep is for that start only.
        t.OnGameStart(kModeLoad, 4);
        t.KeepOnLoadOf(17);
        t.OnGameStart(kModeLoad, 17);
        CHECK(t.Slot() == 4);
        t.OnGameStart(kModeLoad, 17);
        CHECK(t.Slot() == 17);
        // A start of another slot (or a new game) after the keep isn't the reload: its own slot.
        t.OnGameStart(kModeLoad, 4);
        t.KeepOnLoadOf(17);
        t.OnGameStart(kModeLoad, 9);
        CHECK(t.Slot() == 9);
        t.KeepOnLoadOf(17);
        t.OnGameStart(kModeNewGame, 17);
        CHECK(t.Slot() == kNoSlot);

        // Saved once: it has one.
        t.OnSaved(0);
        CHECK(t.Slot() == 0);

        // Not slots: the options (0x15), all slots (0x18), garbage.
        t.OnSaved(0x15);
        t.OnSaved(0x18);
        t.OnSaved(-1);
        CHECK(t.Slot() == 0);

        // A load with a slot out of range.
        t.OnGameStart(kModeLoad, 20);
        CHECK(t.Slot() == kNoSlot);
        t.OnGameStart(kModeLoad, 19);
        CHECK(t.Slot() == 19);
    }

    void ExitChoosesTheReloadOnlyAfterAGameOver()
    {
        ExitState s{true, true, 3, false};
        CHECK(ChooseExit(s) == ExitChoice::Reload);

        ExitState notDead = s;
        notDead.overDeadPhase = false; // GoReset, the ending
        CHECK(ChooseExit(notDead) == ExitChoice::Game);

        ExitState notTitle = s;
        notTitle.toTitle = false; // the Leech Hunter, or elsewhere
        CHECK(ChooseExit(notTitle) == ExitChoice::Game);

        ExitState noSlot = s;
        noSlot.slot = kNoSlot; // a new game never saved
        CHECK(ChooseExit(noSlot) == ExitChoice::Game);

        ExitState blocked = s;
        blocked.blocked = true; // co-op
        CHECK(ChooseExit(blocked) == ExitChoice::Game);
    }

    void RecordsThatCanBeContinued()
    {
        CHECK(!Continuable(kSavePointNone));
        CHECK(!Continuable(kSavePointClear));
        CHECK(Continuable(0x01));
        CHECK(Continuable(0x0B));
        CHECK(Continuable(0x0D));
    }

    void ReadSteps()
    {
        SaveState busy{true, 0, 3, 0x02};
        CHECK(AfterRead(busy, 3) == Step::Reading);

        SaveState ok{false, 0, 3, 0x02};
        CHECK(AfterRead(ok, 3) == Step::Started);

        SaveState error{false, 9, 3, 0x02};
        CHECK(AfterRead(error, 3) == Step::Failed);

        SaveState otherSlot{false, 0, 2, 0x02};
        CHECK(AfterRead(otherSlot, 3) == Step::Failed);

        SaveState empty{false, 0, 3, kSavePointNone};
        CHECK(AfterRead(empty, 3) == Step::Failed);

        SaveState clear{false, 0, 3, kSavePointClear};
        CHECK(AfterRead(clear, 3) == Step::Failed);
    }
}

int main()
{
    TrackerFollowsStartsAndSaves();
    ExitChoosesTheReloadOnlyAfterAGameOver();
    RecordsThatCanBeContinued();
    ReadSteps();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("deathreload_test: ok\n");
    return 0;
}
