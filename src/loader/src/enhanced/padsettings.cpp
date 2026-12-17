// The Controls page's pad rebuilds, on the game thread between frames (Options Menu wiki page, "The Controls page and
// the players' controls"; co-op session feedback of 16 Dec 2026, item 5).
//
// sGamePad::setControlType (0x600AB0) and setKeyboardType (our name, 0x600C50) don't change the players' controls in
// place: each makes new ones and deletes the old (sGamePad +0xBA8.. the halves, +0xC24 / +0xC2C the players'
// cPlayerPad). The Options page calls them when the type changes and every time it closes (applyParam), on move line
// 22's job thread. In single player the menu has the game paused, so nothing reads the controls meanwhile. In co-op a
// running menu (the other player in the room) keeps the charas moving, and what they read of the controls (the
// partner's think, an enemy's hit rumble, ...) could be deleted under them by the job thread. So the calls that can
// come while the game plays (sGamePad::kSetControlTypeCalls, kSetKeyboardTypeCalls) are redirected: off the game
// thread the value is stored at once (what the getters and the options' save compare read) and the rebuild waits for
// the game thread, which runs it after the frame's moves (configsave.cpp's frame hook calls PadSettingsFrame).
//
// A call on the game thread inside the frame (the loader's own apply of the saved options, below) waits for the end of
// the frame too; one outside the frame (start-up) runs at once.
//
// (The guest's crash of item 5 itself came from co-op's menu pad block, which put sGamePad's no-input pad, an object
// inside sGamePad, in player 1's slot: the rebuild deleted it as its own. coop.cpp no longer touches the slot.)
//
// Also here: whether this process applied its save file's options (cSaveManager::applySystemData, watched from
// start-up). A co-op guest that joins from its title's "Press any key" never reads its file, so its options were the
// game's defaults (items 11, 19: "the controller type is reset at every start"); sync_glue.cpp reads and applies them.

#include "padsettings_logic.h"

#include "hook.h"
#include "loader.h"
#include "log.h"

#include "game/pad/sGamePad.h"
#include "game/save/cSaveManager.h"

#include <windows.h>

namespace
{
    using game::pad::sGamePad;
    namespace ps = enhanced::padsettings;

    volatile LONG s_gameThread; // set by the first frame
    volatile LONG s_inFrame;    // the game thread is in the frame's moves (sMain::move)
    volatile LONG s_optionsApplied; // cSaveManager::applySystemData ran in this process
    SRWLOCK s_lock = SRWLOCK_INIT;
    ps::Queue s_queue; // under s_lock
    volatile LONG s_dropped;

    // One rebuild, on the game thread.
    void Rebuild(sGamePad* pad, const ps::Pending& p)
    {
        if (p.op == ps::Op::ControlType)
            pad->setControlType(p.pad, p.value);
        else
            pad->setKeyboardType(p.value);
    }

    void Request(sGamePad* pad, const ps::Pending& p)
    {
        if (ps::RunsNow(static_cast<uint32_t>(s_gameThread), GetCurrentThreadId(), s_inFrame != 0))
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

    void __fastcall Hook_ApplySystemData(game::save::cSaveManager* save)
    {
        save->applySystemData();
        InterlockedExchange(&s_optionsApplied, 1);
    }

    const char* What(const ps::Pending& p)
    {
        return p.op == ps::Op::KeyboardType ? "keyboard type" : p.pad == 0 ? "player 1's control type" : "player 2's control type";
    }
}

namespace enhanced
{
    void PadSettingsBeforeFrame()
    {
        if (s_gameThread == 0)
            InterlockedExchange(&s_gameThread, static_cast<LONG>(GetCurrentThreadId()));
        InterlockedExchange(&s_inFrame, 1);
    }

    void PadSettingsFrame()
    {
        InterlockedExchange(&s_inFrame, 0);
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
            Rebuild(pad, p);
            Log("options: %s %u: the players' controls made on the game thread", What(p), p.value);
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

namespace enhanced
{
    bool SavedOptionsApplied() { return s_optionsApplied != 0; }

    void InstallSavedOptionsWatch()
    {
        using game::save::cSaveManager;
        int n = 0;
        for (auto site : cSaveManager::kApplySystemDataCalls)
            n += BranchGoesTo(site, kCallRel32, cSaveManager::kApplySystemData) ? 1 : 0;
        constexpr int kSites = static_cast<int>(sizeof(cSaveManager::kApplySystemDataCalls) / sizeof(cSaveManager::kApplySystemDataCalls[0]));
        if (n != kSites)
        {
            Log("options: the save file's system data calls not as expected (%d/%d): a co-op guest's own options aren't read", n, kSites);
            return;
        }
        for (auto site : cSaveManager::kApplySystemDataCalls)
            RedirectBranch(site, kCallRel32, cSaveManager::kApplySystemData, CodeAddress(&Hook_ApplySystemData));
    }
}