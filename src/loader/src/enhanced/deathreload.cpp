// Reload the last save after a death (Pause-Menu wiki page, "Game over"): once "You are dead" is over, instead of
// stopping at the title, the game loads the slot it was last saved to or loaded from, the way the title's Load Game
// does (sSaveManager::load, op 5; sGameInfo::setWeskerMode from the record; setGameStartMode(1); aInGameStart). With no
// such slot (a new game never saved) the game goes to the title as before.
//
// The last slot: the game keeps one (sSaveManager::mSlot, set by a successful save or load), but a new game leaves the
// previous game's in it. So the loader follows the starts and the saves (deathreload_logic.h, Tracker):
//  * aInGameStart::init (its vtable's +0x18): mode 1 (a load) is of sSaveManager::mSlot; any other start has none;
//  * cSaveManager::execSave's success, which calls sExtraData::onGameSaved (0x61312E) right after setting mSlot.
//
// The way: the game over pushes cRoomPhaseExit over the dead phase once its fade to black is done
// (sGameOver::youAreDeadUpdate). Its move (vtable +0x1C) is hooked to decide (over the dead phase, going to the title,
// with a slot, no blocker such as co-op). The game still goes to the title: aTitle ends the game (aGame's final, the
// room's phases, the sounds); aInGameStart is a child of aGame, so starting it from the game would keep the dead
// game's room phases (seen: [main, dead] under the new game's main phase). The title is kept hidden (uGUITitle not
// drawn), and on its first frame at the main menu (state 0x1F, as after any game) it is put in 0x3A (where the game's
// own Extras start leaves it: no fade-in, no input) and the load starts from there, as Load Game does. If the load
// fails (a read error, an empty or clear-save slot, 15 s), the title opens its menu: the game over ends as without the
// loader.

#include "deathreload.h"
#include "deathreload_logic.h"
#include "game_area.h"
#include "game/area/aTitle.h"
#include "game/extra/sExtraData.h"
#include "game/game_info/sGameInfo.h"
#include "game/gui/title/uGUITitle.h"
#include "game/room/phase/cRoomPhaseExit.h"
#include "game/room/phase/cRoomPhaseManager.h"
#include "game/save/sSaveManager.h"
#include "guard.h"
#include "hook.h"
#include "loader.h"
#include "log.h"
#include "mt/sArea.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    namespace dr = enhanced::deathreload;

    // Hook sites (Jan 28 2025 build).
    constexpr uintptr_t kInGameStartInitSlot = 0xCB5A80; // aInGameStart's vtable (0xCB5A68) +0x18
    constexpr uintptr_t kInGameStartInit = 0x405140;     // aInGameStart::init
    constexpr uintptr_t kExitMoveSlot = 0xCE6ABC;        // cRoomPhaseExit's vtable (0xCE6AA0) +0x1C
    constexpr uintptr_t kExitMove = 0x608820;            // cRoomPhaseExit::move
    constexpr uintptr_t kSavedCallSite = 0x61312E;       // cSaveManager::execSave, after a successful save
    constexpr uintptr_t kSaved = 0x586E50;               // sExtraData::onGameSaved

    bool s_installed;
    dr::Tracker s_tracker;
    enhanced::DeathReloadBlocker s_blocker;
    enhanced::DeathReloadObserver s_observer;
    bool s_holdTitle;  // DeathReloadHoldTitle: keep the title hidden (co-op's guest while the host reloads)
    bool s_titleHeld;  // the hold hid the title (and parked it in kStateStarted at its menu)

    // The load in progress (game thread).
    dr::Step s_step = dr::Step::Idle;
    int s_slot = dr::kNoSlot;
    bool s_fromExit;      // the game over's exit asked for it (else the test action)
    ULONGLONG s_startMs;
    volatile LONG s_testRequest = -1; // a slot the test action asks for (pipe thread -> game thread)
    volatile LONG s_testForget;       // the test action asks to forget the tracked slot (pipe thread -> game thread)

    // The test action's report, made on the game thread each frame (DeathReloadFrame) and read on the pipe thread.
    SRWLOCK s_reportLock = SRWLOCK_INIT;
    char s_report[64] = "no frame yet";

    void UpdateReport()
    {
        char pause[64];
        enhanced::PauseMenuReport(pause, sizeof(pause));
        char report[sizeof(s_report)];
        std::snprintf(report, sizeof(report), "slot %d step %d %s", s_tracker.Slot() + 1, static_cast<int>(s_step), pause);
        AcquireSRWLockExclusive(&s_reportLock);
        std::memcpy(s_report, report, sizeof(s_report));
        ReleaseSRWLockExclusive(&s_reportLock);
    }

    bool AreaIs(uintptr_t vtable)
    {
        return enhanced::GameAreaVtable() == vtable;
    }

    dr::SaveState ReadSave(int slot)
    {
        dr::SaveState s{};
        auto manager = game::save::sSaveManager::m_instance;
        auto save = manager != nullptr ? manager->mpSave : nullptr;
        if (save == nullptr)
        {
            s.busy = true;
            return s;
        }
        s.busy = save->mOp != 0 || save->mStep != 0;
        s.result = save->mResult;
        s.managerSlot = manager->mSlot;
        s.savePoint = dr::ValidSlot(slot) ? save->mRecords[slot][4] : 0;
        return s;
    }

    void Fail(const char* why)
    {
        enhanced::Log("death: slot %d not loaded (%s); %s", s_slot + 1, why,
                      s_fromExit ? "the game goes to the title" : "nothing changed");
        s_step = dr::Step::Failed;
        if (s_fromExit && s_observer != nullptr)
            s_observer(false, s_slot);
    }

    // One step of the load.
    void Pump()
    {
        if (s_step != dr::Step::Requested && s_step != dr::Step::Reading)
            return;
        if (GetTickCount64() - s_startMs > dr::kTimeoutMs)
        {
            Fail("timed out");
            return;
        }
        auto manager = game::save::sSaveManager::m_instance;
        if (manager == nullptr || manager->mpSave == nullptr)
            return;
        auto save = ReadSave(s_slot);
        if (s_step == dr::Step::Requested)
        {
            if (save.busy)
                return;
            if (!manager->load(s_slot))
            {
                Fail("the save manager refused the load");
                return;
            }
            s_step = dr::Step::Reading;
            return;
        }

        s_step = dr::AfterRead(save, s_slot);
        if (s_step == dr::Step::Reading)
            return;
        if (s_step == dr::Step::Failed)
        {
            char why[64];
            std::snprintf(why, sizeof(why), "result %d, slot %d, save point 0x%02X", save.result, save.managerSlot + 1,
                          save.savePoint);
            Fail(why);
            return;
        }
        auto info = game::game_info::sGameInfo::m_instance;
        auto areas = mt::sArea::mpInstance;
        if (info == nullptr || areas == nullptr)
        {
            Fail("no sGameInfo or sArea");
            return;
        }
        info->setWeskerMode(manager->mpSave->mRecords[s_slot][8] != 0);
        info->setGameStartMode(dr::kModeLoad);
        areas->jump(&game::area::aInGameStart::DTI);
        enhanced::Log("death: slot %d read (save point 0x%02X); starting it (%u ms)", s_slot + 1, save.savePoint,
                      static_cast<unsigned>(GetTickCount64() - s_startMs));
    }

    void Start(int slot, bool fromExit)
    {
        s_slot = slot;
        s_fromExit = fromExit;
        s_startMs = GetTickCount64();
        s_step = dr::Step::Requested;
    }

    void __fastcall Hook_InGameStartInit(game::area::aInGameStart* self)
    {
        enhanced::Guarded([&] {
            auto info = game::game_info::sGameInfo::m_instance;
            auto manager = game::save::sSaveManager::m_instance;
            int mode = info != nullptr ? info->mMode : -1;
            int managerSlot = manager != nullptr ? manager->mSlot : dr::kNoSlot;
            s_tracker.OnGameStart(mode, managerSlot);
            if (s_tracker.Slot() != dr::kNoSlot)
                enhanced::Log("death: game started from slot %d (mode %d)", s_tracker.Slot() + 1, mode);
            else
                enhanced::Log("death: game started with no save slot (mode %d): a death goes to the title until it is saved",
                              mode);
            s_step = dr::Step::Idle;
        });
        self->init();
    }

    void __fastcall Hook_Saved(game::extra::sExtraData* self)
    {
        enhanced::Guarded([&] {
            auto manager = game::save::sSaveManager::m_instance;
            if (manager == nullptr)
                return;
            s_tracker.OnSaved(manager->mSlot);
            enhanced::Log("death: saved to slot %d; a death reloads it", manager->mSlot + 1);
        });
        self->onGameSaved();
    }

    bool ExitOverDeadPhase(const game::room::cRoomPhaseManager* phases)
    {
        int depth = phases->mDepth;
        if (depth < 1 || depth > 8)
            return false;
        for (int i = 0; i < depth; i++)
        {
            if (phases->mStack[i] == dr::kPhaseDead)
                return true;
        }
        return false;
    }

    // Decides at the exit's first frame; the game's move always runs (it goes to the title).
    void ExitMove(game::room::cRoomPhaseManager* phases)
    {
        if (s_step != dr::Step::Idle)
            return;
        auto info = game::game_info::sGameInfo::m_instance;
        dr::ExitState s{};
        s.overDeadPhase = ExitOverDeadPhase(phases);
        if (!s.overDeadPhase)
            return;
        s.toTitle = game::area::aTitle::msbGameReset == 1 && info != nullptr && info->mOmake != 1;
        s.slot = s_tracker.Slot();
        const char* why = s_blocker != nullptr ? s_blocker() : nullptr;
        s.blocked = why != nullptr;
        if (dr::ChooseExit(s) == dr::ExitChoice::Game)
        {
            enhanced::Log("death: game over -> the title (%s)", !s.toTitle ? "not to the title"
                                                                 : why != nullptr ? why
                                                                                  : "no save slot in this game");
            s_step = dr::Step::Failed; // the game's own exit from now on
            if (s_observer != nullptr)
                s_observer(false, s.slot);
            return;
        }
        enhanced::Log("death: game over -> reloading slot %d (through the hidden title)", s.slot + 1);
        Start(s.slot, true);
        if (s_observer != nullptr)
            s_observer(true, s.slot);
    }

    void __fastcall Hook_ExitMove(game::room::cRoomPhaseExit* self, void*, game::room::cRoomPhaseManager* phases)
    {
        enhanced::Guarded([&] { ExitMove(phases); });
        self->move(phases);
    }

    // The title's GUI while the title is the game's area, else nullptr.
    game::gui::uGUITitle* TitleGui()
    {
        if (!AreaIs(game::area::aTitle::kVtable))
            return nullptr;
        auto areas = mt::sArea::mpInstance;
        for (uint32_t i = areas->mCount; i-- > 0;)
        {
            auto area = static_cast<game::area::aTitle*>(areas->mpAreas[i]);
            if (area != nullptr && *reinterpret_cast<uintptr_t*>(area) == game::area::aTitle::kVtable)
                return area->mpGUI;
        }
        return nullptr;
    }

    // The exit's load: from the hidden title.
    void ExitFrame()
    {
        auto title = TitleGui();
        if (title == nullptr)
            return; // still leaving the game, or the title loads
        using game::gui::uGUITitle;
        if (s_step == dr::Step::Started)
        {
            title->mUnitFlags &= ~uGUITitle::kUnitDrawn;
            return;
        }
        title->mUnitFlags &= ~uGUITitle::kUnitDrawn;
        if (s_step == dr::Step::Requested && title->mState != uGUITitle::kStateMenuOpen && title->mState != uGUITitle::kStateMenu &&
            title->mState != uGUITitle::kStateStarted)
        {
            if (GetTickCount64() - s_startMs > dr::kTimeoutMs)
                Fail("the title didn't reach its menu");
            if (s_step == dr::Step::Failed)
                title->mUnitFlags |= uGUITitle::kUnitDrawn;
            return;
        }
        // The title waits in 0x3A from the load's start (no fade-in, no input), as after the Extras' start.
        title->mState = uGUITitle::kStateStarted;
        Pump();
        if (s_step == dr::Step::Failed)
        {
            // As the title would have opened: its main menu.
            title->mState = uGUITitle::kStateMenuOpen;
            title->mUnitFlags |= uGUITitle::kUnitDrawn;
        }
    }

    // DeathReloadHoldTitle: the title hidden and parked as the reload's own (not while this game reloads itself).
    void HoldTitleFrame()
    {
        using game::gui::uGUITitle;
        if (!s_holdTitle && !s_titleHeld)
            return;
        auto title = TitleGui();
        if (title == nullptr)
        {
            s_titleHeld = false; // the title went (the load started) or isn't there yet
            return;
        }
        if (s_fromExit && (s_step == dr::Step::Requested || s_step == dr::Step::Reading || s_step == dr::Step::Started))
            return;
        if (s_holdTitle)
        {
            if (!s_titleHeld)
                enhanced::Log("death: the title is held hidden (another game decides what comes next; title state 0x%X)", title->mState);
            s_titleHeld = true;
            title->mUnitFlags &= ~uGUITitle::kUnitDrawn;
            if (title->mState == uGUITitle::kStateMenuOpen || title->mState == uGUITitle::kStateMenu)
                title->mState = uGUITitle::kStateStarted;
            return;
        }
        // Released: a title we parked opens its menu, as it would have.
        if (title->mState == uGUITitle::kStateStarted)
        {
            title->mState = uGUITitle::kStateMenuOpen;
            enhanced::Log("death: the held title opens its menu");
        }
        title->mUnitFlags |= uGUITitle::kUnitDrawn;
        s_titleHeld = false;
    }
}

namespace enhanced
{
    void InstallDeathReload()
    {
        if (!SlotHolds(kInGameStartInitSlot, kInGameStartInit) || !SlotHolds(kExitMoveSlot, kExitMove) ||
            !BranchGoesTo(kSavedCallSite, kCallRel32, kSaved))
        {
            Log("death: unexpected code; reload after a death not installed");
            return;
        }
        if (!RedirectSlot(kInGameStartInitSlot, kInGameStartInit, CodeAddress(&Hook_InGameStartInit)))
        {
            Log("death: could not write 0x%08X; not installed", static_cast<unsigned>(kInGameStartInitSlot));
            return;
        }
        if (!RedirectBranch(kSavedCallSite, kCallRel32, kSaved, CodeAddress(&Hook_Saved)))
        {
            RedirectSlot(kInGameStartInitSlot, CodeAddress(&Hook_InGameStartInit), kInGameStartInit);
            Log("death: could not write 0x%08X; not installed", static_cast<unsigned>(kSavedCallSite));
            return;
        }
        if (!RedirectSlot(kExitMoveSlot, kExitMove, CodeAddress(&Hook_ExitMove)))
        {
            RedirectBranch(kSavedCallSite, kCallRel32, CodeAddress(&Hook_Saved), kSaved);
            RedirectSlot(kInGameStartInitSlot, CodeAddress(&Hook_InGameStartInit), kInGameStartInit);
            Log("death: could not write 0x%08X; not installed", static_cast<unsigned>(kExitMoveSlot));
            return;
        }
        s_installed = true;
        Log("death: reload hooks: ok");
    }

    bool DeathReloadInstalled()
    {
        return s_installed;
    }

    void SetDeathReloadBlocker(DeathReloadBlocker blocker)
    {
        s_blocker = blocker;
    }

    void SetDeathReloadObserver(DeathReloadObserver observer)
    {
        s_observer = observer;
    }

    void DeathReloadHoldTitle(bool hold)
    {
        s_holdTitle = hold;
    }

    void DeathReloadKeepSlotOnLoadOf(int borrowedSlot)
    {
        s_tracker.KeepOnLoadOf(borrowedSlot);
    }

    void DeathReloadFrame()
    {
        Guarded([] {
            if (InterlockedExchange(&s_testForget, 0) != 0)
            {
                s_tracker.OnGameStart(dr::kModeNewGame, dr::kNoSlot);
                Log("death: test: tracked slot cleared");
            }
            UpdateReport();
        });
        if (!s_installed)
            return;
        Guarded([] {
            LONG request = InterlockedExchange(&s_testRequest, -1);
            if (request >= 0)
            {
                if (!AreaIs(game::area::aTitle::kVtable))
                    Log("death: test load of slot %d refused: not on the title screen", request + 1);
                else if (s_step == dr::Step::Requested || s_step == dr::Step::Reading)
                    Log("death: test load of slot %d refused: a load runs", request + 1);
                else
                {
                    Log("death: test load of slot %d", request + 1);
                    Start(request, false);
                }
            }
            if (s_step == dr::Step::Requested || s_step == dr::Step::Reading || s_step == dr::Step::Started)
            {
                if (s_fromExit)
                    ExitFrame();
                else
                    Pump();
            }
            HoldTitleFrame();
        });
    }

    bool DeathReloadTest(int op, int arg, char* message, size_t size)
    {
        switch (op)
        {
        case 0:
            // Made on the game thread (the last frame's).
            AcquireSRWLockShared(&s_reportLock);
            std::snprintf(message, size, "%s", s_report);
            ReleaseSRWLockShared(&s_reportLock);
            return true;
        case 2:
            if (!s_installed || !dr::ValidSlot(arg))
            {
                std::snprintf(message, size, !s_installed ? "not installed" : "slot out of range");
                return false;
            }
            InterlockedExchange(&s_testRequest, arg);
            std::snprintf(message, size, "load of slot %d queued", arg + 1);
            return true;
        case 3:
            InterlockedExchange(&s_testForget, 1);
            std::snprintf(message, size, "tracked slot clear queued");
            return true;
        default:
            std::snprintf(message, size, "unknown op");
            return false;
        }
    }
}
