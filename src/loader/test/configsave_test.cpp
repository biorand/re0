// The config.ini save's rules (src/enhanced/configsave_logic.h): when the Options menu closed, whether the settings
// changed, and when nothing may be written.
#include "enhanced/configsave_logic.h"

#include <cstdio>
#include <cstring>

using namespace enhanced::configsave;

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

    const int kTitle = 1, kSubMenu = 2;

    void TestWatch()
    {
        OptionsWatch w;
        // The title's manager moves closed, then opens (start() sets mState 1 outside move), goes through the list and
        // a page, closes.
        CHECK(StepOptionsWatch(w, &kTitle, 0) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kTitle, 1) == OptionsEvent::Opened);
        CHECK(StepOptionsWatch(w, &kTitle, 3) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kTitle, 14) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kTitle, kManagerClosing) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kTitle, kManagerClosed) == OptionsEvent::Closed);
        CHECK(StepOptionsWatch(w, &kTitle, kManagerClosed) == OptionsEvent::None);

        // Quit Game: 0x15 -> 0x16, which keeps moving until the title.
        CHECK(StepOptionsWatch(w, &kSubMenu, 2) == OptionsEvent::Opened);
        CHECK(StepOptionsWatch(w, &kSubMenu, kManagerClosing) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kSubMenu, kManagerQuitToTitle) == OptionsEvent::Closed);
        CHECK(StepOptionsWatch(w, &kSubMenu, kManagerQuitToTitle) == OptionsEvent::None);

        // A closed manager moving in the same frames as the open one (the old in-game manager left in 0x16 after Quit
        // Game while the title's Options are open) doesn't hide the open one's close.
        CHECK(StepOptionsWatch(w, &kTitle, 3) == OptionsEvent::Opened);
        CHECK(StepOptionsWatch(w, &kSubMenu, kManagerQuitToTitle) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kTitle, 4) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kSubMenu, kManagerQuitToTitle) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kSubMenu, kManagerClosed) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kTitle, kManagerClosed) == OptionsEvent::Closed);
        CHECK(!w.open);

        // A manager released while open: the next one to open takes over, and the released one's closed moves (a new
        // manager at its address) report nothing.
        CHECK(StepOptionsWatch(w, &kTitle, 3) == OptionsEvent::Opened);
        CHECK(StepOptionsWatch(w, &kSubMenu, 1) == OptionsEvent::Opened);
        CHECK(StepOptionsWatch(w, &kTitle, 0) == OptionsEvent::None);
        CHECK(StepOptionsWatch(w, &kSubMenu, 0) == OptionsEvent::Closed);
    }

    void TestCountChanged()
    {
        std::vector<ItemValue> a = {{1, 3}, {4, 60}, {5, 1}};
        // Doubles compare by their bits.
        double half = 0.5;
        uint64_t bits;
        std::memcpy(&bits, &half, sizeof(bits));
        a.push_back({3, bits});

        auto b = a;
        CHECK(CountChanged(a, b) == 0);
        b[0].bits = 4; // Resolution's enum
        CHECK(CountChanged(a, b) == 1);
        b[2].bits = 0; // VSYNC ON -> OFF
        CHECK(CountChanged(a, b) == 2);
        b = a;
        b[1].type = 1; // the same bits under another type
        CHECK(CountChanged(a, b) == 1);
        b = a;
        b.push_back({4, 0});
        CHECK(CountChanged(a, b) == 1);
        CHECK(CountChanged({}, a) == a.size());
        CHECK(CountChanged(a, {}) == a.size());
    }

    void TestNextAction()
    {
        // The first frame takes the baseline; later frames do nothing until a close.
        CHECK(NextAction(false, false, false) == Action::TakeBaseline);
        CHECK(NextAction(false, true, false) == Action::None);
        CHECK(NextAction(true, true, false) == Action::Compare);
        // A close with no baseline compares with nothing, so it writes.
        CHECK(NextAction(true, false, false) == Action::Compare);
        // Once the game's own exit write has run, the items are being deleted: nothing.
        for (bool closed : {false, true})
            for (bool baseline : {false, true})
                CHECK(NextAction(closed, baseline, true) == Action::None);
    }
}

int main()
{
    TestWatch();
    TestCountChanged();
    TestNextAction();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("configsave_test: ok\n");
    return 0;
}
