// The pad settings' rules (src/enhanced/padsettings_logic.h): which rebuilds run at once, and the queue of the others.
#include "enhanced/padsettings_logic.h"

#include <cstdio>

using namespace enhanced::padsettings;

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

    void TestRunsNow()
    {
        CHECK(RunsNow(0, 1234, false));     // before the first frame: at once (start-up)
        CHECK(RunsNow(0, 1234, true));
        CHECK(RunsNow(1234, 1234, false));  // the game thread between frames
        CHECK(!RunsNow(1234, 1234, true));  // the game thread inside the frame (the loader's apply of the saved options)
        CHECK(!RunsNow(1234, 5678, false)); // the Options' job thread
        CHECK(!RunsNow(1234, 5678, true));
    }

    void TestQueue()
    {
        // The Controls page closing: sGameConfig::setControlType (players 1 and 2), then the keyboard type.
        Queue q;
        CHECK(q.Empty());
        CHECK(q.Push({Op::ControlType, 0, 3}));
        CHECK(q.Push({Op::ControlType, 1, 3}));
        CHECK(q.Push({Op::KeyboardType, 0, 1}));
        auto items = q.Take();
        CHECK(items.size() == 3);
        CHECK(items[0] == (Pending{Op::ControlType, 0, 3}));
        CHECK(items[1] == (Pending{Op::ControlType, 1, 3}));
        CHECK(items[2] == (Pending{Op::KeyboardType, 0, 1}));
        CHECK(q.Empty());

        // Left, Left, Right within a frame: each setting's last request, once, in the order the last ones came.
        CHECK(q.Push({Op::ControlType, 0, 4}));
        CHECK(q.Push({Op::ControlType, 1, 4}));
        CHECK(q.Push({Op::ControlType, 0, 3}));
        CHECK(q.Push({Op::ControlType, 1, 3}));
        CHECK(q.Push({Op::KeyboardType, 0, 0}));
        CHECK(q.Push({Op::ControlType, 0, 4}));
        CHECK(q.Push({Op::ControlType, 1, 4}));
        items = q.Take();
        CHECK(items.size() == 3);
        CHECK(items[0] == (Pending{Op::KeyboardType, 0, 0}));
        CHECK(items[1] == (Pending{Op::ControlType, 0, 4}));
        CHECK(items[2] == (Pending{Op::ControlType, 1, 4}));

        // Full: distinct settings past the bound are dropped (only three exist; more is a bug the caller logs).
        Queue full;
        for (uint32_t i = 0; i < Queue::kMax; i++)
            CHECK(full.Push({Op::ControlType, 10 + i, 0}));
        CHECK(!full.Push({Op::ControlType, 99, 0}));
        CHECK(full.Size() == Queue::kMax);
        // A setting already queued still replaces its request.
        CHECK(full.Push({Op::ControlType, 10, 2}));
        CHECK(full.Size() == Queue::kMax);
    }
}

int main()
{
    TestRunsNow();
    TestQueue();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("padsettings_test: ok\n");
    return 0;
}
