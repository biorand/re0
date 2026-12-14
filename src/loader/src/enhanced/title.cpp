// Title screen settings of Options > Enhanced (optionsmenu.cpp): "Skip intro video" goes straight to the title
// instead of playing the intro movie at boot, and "Disable demos" keeps the title's attract demo from starting when
// "Press any key" is left alone.
//
// The title's states are described with game::uGUITitle (see also the Title Screen wiki page). The hooks: state 4's
// jump-table stub (0x5EBB52: mov ecx, esi; pop esi; jmp uGUITitle::intro) jumps to ours, which goes to the title once
// the fade is ready instead of starting mt10, unless the attract is playing; and the idle timer's check at 0x5ECED4
// (state 7, 0x5ECEC0) says the timer hasn't run out while demos are off (the timer doesn't advance).

#include "game/gui/fade/sFade.h"
#include "game/gui/title/uGUITitle.h"
#include "hook.h"
#include "loader.h"
#include "log.h"
#include "mt/cTimer.h"

#include <cstdint>

namespace
{
    // Hook sites (Jan 28 2025 build).
    constexpr uintptr_t kIntroJumpSite = 0x5EBB55; // jmp in state 4's stub of the jump table 0x5EBD18
    constexpr uintptr_t kIntro = 0x5EB280;         // uGUITitle::intro, where it jumps
    constexpr uintptr_t kIdleCallSite = 0x5ECED4;  // call in state 7 (0x5ECEC0)
    constexpr uintptr_t kTimerUpdate = 0x65E600;   // cTimer::update, what it calls

    bool s_installed;
    bool s_attract; // the idle timer ran out: the attract's movies are playing

    void __fastcall Hook_IntroState(game::uGUITitle* title)
    {
        if (!s_attract && enhanced::SkipIntroSetting())
        {
            auto fade = game::sFade::instance;
            auto gui = fade != nullptr ? fade->mpGUIFade : nullptr;
            if (gui != nullptr)
            {
                // As state 4 does, wait for the fade before going on.
                if (gui->mFadeDone == 1)
                {
                    enhanced::Log("title: intro movie skipped");
                    title->toTitle();
                }
                return;
            }
        }
        title->intro();
    }

    bool __fastcall Hook_IdleTimer(mt::cTimer* timer)
    {
        // Runs every frame of "Press any key", so the attract is over whenever this is called.
        s_attract = false;
        if (enhanced::DisableDemosSetting())
            return false;
        if (!timer->update())
            return false;
        s_attract = true;
        return true;
    }
}

namespace enhanced
{
    void InstallTitleHooks()
    {
        if (!BranchGoesTo(kIntroJumpSite, kJmpRel32, kIntro) || !BranchGoesTo(kIdleCallSite, kCallRel32, kTimerUpdate))
        {
            Log("title: unexpected code; intro and demo settings not installed");
            return;
        }
        if (!RedirectBranch(kIntroJumpSite, kJmpRel32, kIntro, CodeAddress(&Hook_IntroState)))
        {
            Log("title: could not write 0x%08X; intro and demo settings not installed", static_cast<unsigned>(kIntroJumpSite));
            return;
        }
        if (!RedirectBranch(kIdleCallSite, kCallRel32, kTimerUpdate, CodeAddress(&Hook_IdleTimer)))
        {
            RedirectBranch(kIntroJumpSite, kJmpRel32, CodeAddress(&Hook_IntroState), kIntro);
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
