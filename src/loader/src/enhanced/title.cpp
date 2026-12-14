// Title screen settings of Options > Enhanced (optionsmenu.cpp): "Skip intro video" goes straight to the title
// instead of playing the intro movie at boot, and "Disable demos" keeps the title's attract demo from starting when
// "Press any key" is left alone.
//
// The title (Jan 28 2025 build; see the Title Screen wiki page). Vtable 0xCE2A08, update 0x5EBAD0 (slot 0xCE2A28)
// switches on the state +0x27C through the jump table 0x5EBD18. Its constructor (0x5EA530) starts it in state 4, or
// in 6 / 0x1F when it comes back from a game (0xDCC130 / 0xDCC131). The movies go through sEventMovie (*0xDCBEB0):
// play 0x5FC820(id), done 0x5FC740, skipped by a key 0x5FC6A0; the ids are in the table 0xD99540.
//   0  plays mclb (0x2E) -> 1: when it ends -> 2, when it is skipped -> the title
//   2  plays playdemo (0x2D) -> 3: when it ends -> 4, when it is skipped -> the title
//   4  waits for the fade (sFade *0xDCBEA4, +0x20 +0x280 == 1), then plays mt10_<jp|us|eu> (0x2C) -> 5: when it
//      ends or is skipped -> the title
//   6  the title appears; 7 "Press any key"
// "The title" is 0x5EDA00: fade in (0.5 s), the title's GUI on, state 6. At boot only state 4 runs, so mt10 is the
// intro movie. In state 7 the idle timer (cTimer at +0x28C, flags +0x29C, 15 s set by state 6) is checked with
// 0x65E600 (at 0x5ECED4), which also advances it. When it has run out the attract starts: state 0 when 0x544C20 is 1
// (the "jp" movies), else state 2, so playdemo and then mt10.
//
// The hooks: state 4's jump-table stub (0x5EBB52: mov ecx, esi; pop esi; jmp 0x5EB280) jumps to ours, which goes
// to the title once the fade is ready instead of starting mt10, unless the attract is playing; and the idle
// timer's check at 0x5ECED4 says the timer hasn't run out while demos are off (the timer doesn't advance).

#include "hook.h"
#include "loader.h"
#include "log.h"

#include <cstdint>
#include <cstring>

namespace
{
    constexpr uintptr_t kIntroJumpSite = 0x5EBB55;  // jmp in state 4's stub of the jump table 0x5EBD18
    constexpr uintptr_t kIntroState = 0x5EB280;     // void __thiscall(title): state 4
    constexpr uintptr_t kToTitle = 0x5EDA00;        // void __thiscall(title): fade in, the title, state 6
    constexpr uintptr_t kIdleCallSite = 0x5ECED4;   // state 7 (0x5ECEC0)
    // bool __thiscall(cTimer*): advances a running timer; true once it ran out or when it isn't running (flags +0x10
    // & 1 clear), false while it runs or is paused (flag 4). State 6 always starts it before state 7.
    constexpr uintptr_t kTimerExpired = 0x65E600;
    constexpr uintptr_t kFade = 0xDCBEA4;           // sFade*
    constexpr size_t kFadeGui = 0x20;               // uGUIFade*
    constexpr size_t kFadeReady = 0x280;            // u8: state 4 waits for 1

    using TitleFn = void(__thiscall*)(void*);
    using TimerFn = bool(__thiscall*)(void*);

    bool s_installed;
    bool s_attract; // the idle timer ran out: the attract's movies are playing

    void __fastcall Hook_IntroState(void* title)
    {
        if (!s_attract && enhanced::SkipIntroSetting())
        {
            auto fade = *reinterpret_cast<uint8_t**>(kFade);
            auto gui = fade != nullptr ? *reinterpret_cast<uint8_t**>(fade + kFadeGui) : nullptr;
            if (gui != nullptr)
            {
                // As state 4 does, wait for the fade before going on.
                if (gui[kFadeReady] == 1)
                {
                    enhanced::Log("title: intro movie skipped");
                    reinterpret_cast<TitleFn>(kToTitle)(title);
                }
                return;
            }
        }
        reinterpret_cast<TitleFn>(kIntroState)(title);
    }

    bool __fastcall Hook_IdleTimer(void* timer)
    {
        // Runs every frame of "Press any key", so the attract is over whenever this is called.
        s_attract = false;
        if (enhanced::DisableDemosSetting())
            return false;
        if (!reinterpret_cast<TimerFn>(kTimerExpired)(timer))
            return false;
        s_attract = true;
        return true;
    }

    // A `call rel32` (0xE8) or `jmp rel32` (0xE9) at site that goes to expected.
    bool IsBranch(uintptr_t site, uint8_t opcode, uintptr_t expected)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        return p[0] == opcode && site + 5 + rel == expected;
    }

    bool WriteBranch(uintptr_t site, uint8_t opcode, uintptr_t target)
    {
        uint8_t code[5] = {opcode};
        int32_t rel = static_cast<int32_t>(target - (site + 5));
        std::memcpy(code + 1, &rel, sizeof(rel));
        return enhanced::WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code));
    }
}

namespace enhanced
{
    void InstallTitleHooks()
    {
        if (!IsBranch(kIntroJumpSite, 0xE9, kIntroState) || !IsBranch(kIdleCallSite, 0xE8, kTimerExpired))
        {
            Log("title: unexpected code; intro and demo settings not installed");
            return;
        }
        if (!WriteBranch(kIntroJumpSite, 0xE9, reinterpret_cast<uintptr_t>(&Hook_IntroState)))
        {
            Log("title: could not write 0x%08X; intro and demo settings not installed", static_cast<unsigned>(kIntroJumpSite));
            return;
        }
        if (!WriteBranch(kIdleCallSite, 0xE8, reinterpret_cast<uintptr_t>(&Hook_IdleTimer)))
        {
            WriteBranch(kIntroJumpSite, 0xE9, kIntroState);
            Log("title: could not write 0x%08X; intro and demo settings not installed", static_cast<unsigned>(kIdleCallSite));
            return;
        }
        s_installed = true;
        Log("title: intro and demo hooks: ok");
    }

    bool TitleHooksInstalled()
    {
        return s_installed;
    }
}
