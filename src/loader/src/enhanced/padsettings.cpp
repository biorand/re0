// The Controls page's pad rebuilds, on the game thread between frames (Options Menu wiki page, "The Controls page and
// the players' controls"; co-op session feedback of 16 Dec 2026, item 5).
//
// sGamePad::setControlType (0x600AB0) and setKeyboardType (our name, 0x600C50) don't change the players' controls in
// place: each makes new ones and deletes the old (sGamePad +0xBA8.. the halves, +0xC24 / +0xC2C the players'
// cPlayerPad). The Options page calls them when the type changes and every time it closes (applyParam), on move line
// 22's job thread. In single player the menu has the game paused, so nothing reads the controls meanwhile. In co-op:
//  * the menu player's controls slot holds sGamePad's no-input pad while a menu is open (coop.cpp, the menu pad
//    block), an object inside sGamePad; the rebuild deleted it as if the game had made it: heap corruption, and the
//    guest's game closed ~2 s after leaving the Controls page (no access violation in game code, so no CRASH line);
//  * a running menu (the other player in the room) keeps the charas moving, and their thinks read the controls on the
//    game thread while the job thread deletes them.
// So the calls that can come while the game plays (sGamePad::kSetControlTypeCalls, kSetKeyboardTypeCalls) are
// redirected: off the game thread the value is stored at once (what the getters and the options' save compare read)
// and the rebuild waits for the game thread, which runs it after the frame's moves (configsave.cpp's frame hook calls
// PadSettingsFrame), with the co-op menu pad block lifted around it.

#include "padsettings_logic.h"

#include "coop/coop.h"
#include "hook.h"
#include "loader.h"
#include "log.h"

#include "game/pad/sGamePad.h"

#include <windows.h>

namespace
{
    using game::pad::sGamePad;
    namespace ps = enhanced::padsettings;

    volatile LONG s_gameThread; // set by the first frame
    SRWLOCK s_lock = SRWLOCK_INIT;
    ps::Queue s_queue; // under s_lock
    volatile LONG s_dropped;

    // One rebuild, on the game thread: the co-op menu pad block gives the slot back to the game first, and takes the
    // new controls after.
    // Returns whether the block was lifted for it.
    bool Rebuild(sGamePad* pad, const ps::Pending& p)
    {
        bool blocked = enhanced::coop::SuspendMenuPadBlock();
        if (p.op == ps::Op::ControlType)
            pad->setControlType(p.pad, p.value);
        else
            pad->setKeyboardType(p.value);
        if (blocked)
            enhanced::coop::ResumeMenuPadBlock();
        return blocked;
    }

    void Request(sGamePad* pad, const ps::Pending& p)
    {
        if (ps::RunsNow(static_cast<uint32_t>(s_gameThread), GetCurrentThreadId()))
        {
            Rebuild(pad, p);
            return;
        }
        // The value now, the controls on the game thread.
        if (p.op == ps::Op::ControlType && p.pad < 2)
            pad->mControlTypes[p.pad] = p.value;
        else if (p.op == ps::Op::KeyboardType)
            pad->mKeyboardType = p.value;
        AcquireSRWLockExclusive(&s_lock);
        bool ok = s_queue.Push(p);
        ReleaseSRWLockExclusive(&s_lock);
        if (!ok)
            InterlockedIncrement(&s_dropped);
    }

    void __fastcall Hook_SetControlType(sGamePad* pad, void* /*edx*/, uint32_t ch, uint32_t type)
    {
        Request(pad, {ps::Op::ControlType, ch, type});
    }

    void __fastcall Hook_SetKeyboardType(sGamePad* pad, void* /*edx*/, uint32_t type)
    {
        Request(pad, {ps::Op::KeyboardType, 0, type});
    }

    const char* What(const ps::Pending& p)
    {
        return p.op == ps::Op::KeyboardType ? "keyboard type" : p.pad == 0 ? "player 1's control type" : "player 2's control type";
    }
}

namespace enhanced
{
    void PadSettingsFrame()
    {
        if (s_gameThread == 0)
            InterlockedExchange(&s_gameThread, static_cast<LONG>(GetCurrentThreadId()));
        AcquireSRWLockExclusive(&s_lock);
        auto items = s_queue.Take();
        ReleaseSRWLockExclusive(&s_lock);
        if (LONG dropped = InterlockedExchange(&s_dropped, 0))
            Log("options: %ld pad setting request(s) dropped (the queue was full)", dropped);
        if (items.empty())
            return;
        auto pad = sGamePad::mpInstance;
        if (pad == nullptr)
            return;
        for (const auto& p : items)
        {
            bool blocked = Rebuild(pad, p);
            Log("options: %s %u: the players' controls made on the game thread%s", What(p), p.value,
                blocked ? " (the co-op menu's no-input pad kept out of it)" : "");
        }
    }

    void InstallPadSettings()
    {
        int n = 0, total = 0;
        for (auto site : sGamePad::kSetControlTypeCalls)
        {
            total++;
            n += BranchGoesTo(site, kCallRel32, sGamePad::kSetControlType) ? 1 : 0;
        }
        for (auto site : sGamePad::kSetKeyboardTypeCalls)
        {
            total++;
            n += BranchGoesTo(site, kCallRel32, sGamePad::kSetKeyboardType) ? 1 : 0;
        }
        if (n != total)
        {
            Log("options: pad setting calls not as expected (%d/%d); the Controls page rebuilds the controls where it runs", n, total);
            return;
        }
        for (auto site : sGamePad::kSetControlTypeCalls)
            RedirectBranch(site, kCallRel32, sGamePad::kSetControlType, CodeAddress(&Hook_SetControlType));
        for (auto site : sGamePad::kSetKeyboardTypeCalls)
            RedirectBranch(site, kCallRel32, sGamePad::kSetKeyboardType, CodeAddress(&Hook_SetKeyboardType));
        Log("options: the Controls page's pad rebuilds run on the game thread between frames (%d calls)", total);
    }
}
