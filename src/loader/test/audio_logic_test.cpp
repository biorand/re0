// The audio device follow's decisions (src/enhanced/audio_logic.h): which XAudio2 device is Windows' default output,
// and when the game's output is made again.
#include "enhanced/audio_logic.h"

#include <cstdio>

using namespace enhanced::audio;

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

    const wchar_t* kSpeakers = L"{0.0.0.00000000}.{d8c57d36-5e87-48b5-bf8a-fe21bbe03dae}";
    const wchar_t* kHeadset = L"{0.0.0.00000000}.{07F35729-914A-441D-86C1-3B6C767626D3}";

    void SameIdIgnoresCase()
    {
        CHECK(SameId(kHeadset, L"{0.0.0.00000000}.{07f35729-914a-441d-86c1-3b6c767626d3}"));
        CHECK(!SameId(kHeadset, kSpeakers));
        CHECK(!SameId(L"", L""));
        CHECK(!SameId(kHeadset, L"{0.0.0.00000000}"));
    }

    void PickDeviceFindsTheDefault()
    {
        std::vector<Device> devices = {{kSpeakers, 0xF}, {kHeadset, 0}};
        CHECK(PickDevice(devices, kHeadset) == 1);
        CHECK(PickDevice(devices, L"{0.0.0.00000000}.{D8C57D36-5E87-48B5-BF8A-FE21BBE03DAE}") == 0);
        // Not listed (XAudio2's list is older, or there is no default): XAudio2's console default, else device 0.
        CHECK(PickDevice(devices, L"{0.0.0.00000000}.{unknown}") == 0);
        CHECK(PickDevice({{kSpeakers, 0}, {kHeadset, kRoleDefaultConsole}}, L"") == 1);
        CHECK(PickDevice({{kSpeakers, 0}, {kHeadset, 0}}, L"") == 0);
        CHECK(PickDevice({}, kHeadset) == -1);
    }

    State Bound(const wchar_t* id)
    {
        State s;
        s.haveGraph = true;
        s.boundId = id;
        return s;
    }

    void DecideFollowsTheDefault()
    {
        CHECK(Decide(Bound(kSpeakers), kSpeakers) == Reason::None);
        CHECK(Decide(Bound(kSpeakers), L"{0.0.0.00000000}.{D8C57D36-5E87-48B5-BF8A-FE21BBE03DAE}") == Reason::None);
        CHECK(Decide(Bound(kSpeakers), kHeadset) == Reason::DefaultChanged);
        // No default output at all (the last device was unplugged): stay, unless the device is gone.
        CHECK(Decide(Bound(kSpeakers), L"") == Reason::None);
        State lost = Bound(kSpeakers);
        lost.boundLost = true;
        CHECK(Decide(lost, L"") == Reason::DeviceLost);
        CHECK(Decide(lost, kHeadset) == Reason::DeviceLost);
    }

    void DecideRespectsTheSetting()
    {
        State off = Bound(kSpeakers);
        off.enabled = false;
        CHECK(Decide(off, kHeadset) == Reason::None);
        off.boundLost = true;
        CHECK(Decide(off, kHeadset) == Reason::None);
        // A stopped engine is rebuilt even with the setting off: otherwise the game stays silent.
        off.criticalError = true;
        CHECK(Decide(off, kSpeakers) == Reason::CriticalError);
        State forced = Bound(kSpeakers);
        forced.enabled = false;
        forced.forced = true;
        CHECK(Decide(forced, kSpeakers) == Reason::Forced);
    }

    void DecideNeedsTheGraph()
    {
        State none;
        none.forced = true;
        none.criticalError = true;
        CHECK(Decide(none, kHeadset) == Reason::None);
    }
}

int main()
{
    SameIdIgnoresCase();
    PickDeviceFindsTheDefault();
    DecideFollowsTheDefault();
    DecideRespectsTheSetting();
    DecideNeedsTheGraph();
    if (g_failures == 0)
        std::printf("audio_logic_test: all passed\n");
    return g_failures == 0 ? 0 : 1;
}
