// The pause menu (Pause-Menu wiki page):
//  * Esc opens it during play, as the pad's Start does. The game's own keyboard key was Alt, which no longer reaches the
//    game at all (display.cpp takes it out of the keyboard: Alt is only for Alt+Enter). Esc only in
//    plain play: the room in its main phase, no menu (pausemenu_logic.h). Everywhere else Esc keeps its meaning; in
//    the menu it is Cancel already (uGameGUI::getPadTrigger), which closes it.
//  * An "Options" row between Back and Quit Game opens the status screen's own Options (sSubMenu::mpOption, the
//    in-game uOptionManager, with Quit Game and the loader's Enhanced page); closing it comes back to the menu.
//
// The menu is game::gui::uGUIPause (see its header). The hooks are its vtable's move and onLoadEnd and sGamePause's
// move:
//  * onLoadEnd: after the game binds its rows, i_exit is duplicated (mt::uGUI::duplicateInstance, as
//    uGUIDialLock::onLoadEnd does) into a third row with our text and the status screen's help line
//    ("Change settings", message_status_msg 3).
//  * move, state 1 (it opens): after the game's start, the rows are laid out for this opening: with Options when it
//    can open (the pause is over the main phase and the Options manager is free), else the game's two rows.
//  * move, state 3 (input), with Options: ours instead of the game's (0x5CCC60): three rows; Back and Quit Game do
//    what the game's do (mCursor holds the game's row for its later states).
//  * Options, as the status screen opens them (0x5D8498 .. 0x5D83FD): the menu is hidden (not drawn, it still moves),
//    the screen fades to black, then the manager starts (its list fades in from black). It fades out on every exit
//    and waits for it, so it ends black: the screen fades back in under the menu, whose input comes back once that is
//    done. The manager, its pages and the fade run on move line 22, which pause mode 6 stops: from the fade out to the
//    end of the fade in, line 22 is let run each frame (Options don't open when another pause mode stops it too). The
//    room stays paused (sRoomControl::move stops while mode 6 is on), and so do the charas and the play time.
//  * The Options' Quit Game closes the pause menu itself (sGamePause::forceDisableGamePause) and goes to the title:
//    the menu's state 5 (phaseGameReset), which brings back the volume and the paused sounds, doesn't run then, so
//    ours does what it does.
//  * sGamePause::move: Esc. It also gives deathreload.cpp its per-frame step (it runs in every area).

#include "deathreload.h"
#include "game_area.h"
#include "game/gui/cGUIObjMessageGame.h"
#include "game/gui/fade/sFade.h"
#include "game/gui/pause/uGUIPause.h"
#include "game/gui/sGameGUI.h"
#include "game/gui/sub/sSubMenu.h"
#include "game/pad/sGamePad.h"
#include "game/room/sRoomControl.h"
#include "game/sound/sBH0Sound.h"
#include "game/system/sGamePause.h"
#include "game/unit/sGameUnit.h"
#include "guard.h"
#include "hook.h"
#include "loader.h"
#include "log.h"
#include "mt/cGUIInstance.h"
#include "mt/sKeyboard.h"
#include "mt/sMain.h"
#include "mt/uGUI.h"
#include "pausemenu_logic.h"

#include <cstdint>
#include <cstdio>

namespace
{
    namespace pm = enhanced::pausemenu;
    using game::gui::uGUIPause;

    // Hook sites (Jan 28 2025 build).
    constexpr uintptr_t kPauseMoveSlot = 0xCE5DD4;    // sGamePause's vtable (0xCE5DBC) +0x18
    constexpr uintptr_t kPauseMove = 0x601610;        // sGamePause::move, what the slot holds
    constexpr uintptr_t kGuiMoveSlot = 0xCDFE88;      // uGUIPause's vtable (0xCDFE68) +0x20
    constexpr uintptr_t kGuiMove = 0x5CC820;          // uGUIPause::move
    constexpr uintptr_t kGuiLoadEndSlot = 0xCDFF44;   // uGUIPause's vtable +0xDC
    constexpr uintptr_t kGuiLoadEnd = 0x5CC8F0;       // uGUIPause::onLoadEnd

    constexpr uint32_t kVkEscape = 0x1B;
    constexpr uint32_t kPadStart = 0x8;               // sPad's Start bit (the menu's cancel adds it, 0x5CCC7F)
    constexpr uint32_t kRepeatUp = 0x10010;
    constexpr uint32_t kRepeatDown = 0x40040;
    constexpr uint32_t kSoundDecide = 0x800, kSoundCancel = 0x801, kSoundCursor = 0x802;
    constexpr int kOptionsLine = 22;                  // uOptionManager and its pages (sUnit::addBottom 0x16)
    constexpr int kPauseMode = 6;                     // the pause menu's

    bool s_installed;
    enhanced::PauseEscBlocker s_escBlocker;

    // The menu's extra row and this opening's state. One menu at a time: sGamePause::initGamePause makes a new one
    // (and onLoadEnd binds it); our state follows the one onLoadEnd saw last.
    struct Menu
    {
        uGUIPause* gui;
        mt::cGUIInstAnimation* optionsRow;     // the duplicated i_exit
        game::gui::cGUIObjMessageGame* optionsText;
        mt::cGUIObject* optionsArea;
        float row0Y;          // i_exit's y (row 0)
        float arrow0Y;        // the arrow's y on row 0 (state 1 puts it there)
        bool withOptions;     // this opening has the Options row
        int cursor;           // our row
        pm::OptionsStep step; // the Options: Closed, or fading out, open, fading in
        game::gui::uOptionManager* manager;
        uint32_t managerFlagsAdded; // the cUnit bits we turned on for it (the status screen's are off while it is closed)
        bool lineReleased;    // line 22 was let run this opening
    };
    Menu s_menu;

    const char* s_label = "<CNTR>Options";

    bool InGame()
    {
        return enhanced::GameAreaVtable() == game::area::aGame::kVtable;
    }

    int RoomPhase()
    {
        auto room = game::room::sRoomControl::m_instance;
        return room != nullptr ? room->mPhases.mPhase : -1;
    }

    int SubMenuMode()
    {
        auto sub = game::gui::sSubMenu::m_instance;
        return sub != nullptr ? sub->mMode : -1;
    }

    // --- Esc -----------------------------------------------------------------------------------------------------

    void CheckEsc(game::pause::sGamePause* pause)
    {
        auto keyboard = mt::sKeyboard::mpInstance;
        if (keyboard == nullptr || !keyboard->pressed(kVkEscape))
            return;
        pm::EscState s{};
        s.escPressed = true;
        s.pauseState = pause->mState;
        s.keyEnabled = pause->mKeyEnabled != 0;
        s.inGame = InGame();
        s.roomPhase = RoomPhase();
        s.subMenuMode = SubMenuMode();
        if (!pm::EscOpensPause(s))
            return;
        if (const char* why = s_escBlocker != nullptr ? s_escBlocker() : nullptr)
        {
            enhanced::Log("pause: Esc: not opened (%s)", why);
            return;
        }
        pause->enableGamePause();
        enhanced::Log("pause: Esc: %s", pause->mState == 1 ? "menu opened" : "the game refused (isPossibleGamePause)");
    }

    // --- The Options row -----------------------------------------------------------------------------------------

    void SetRowY(mt::cGUIInstAnimation* row, int index)
    {
        if (row != nullptr)
            row->setPositionY(pm::RowY(s_menu.row0Y, uGUIPause::kRowSpacing, index));
    }

    void Layout(uGUIPause* gui, bool withOptions)
    {
        auto layout = pm::LayoutFor(withOptions);
        SetRowY(gui->mpReset, layout.quitRow);
        if (s_menu.optionsRow != nullptr)
        {
            SetRowY(s_menu.optionsRow, 1);
            s_menu.optionsRow->setVisible(layout.optionsVisible);
        }
    }

    bool OptionsBusy();
    void StepOptions(uGUIPause* gui, bool pauseOpen);

    void BindOptionsRow(uGUIPause* gui)
    {
        if (OptionsBusy())
            StepOptions(nullptr, false);
        s_menu = Menu{};
        s_menu.gui = gui;
        if (gui->mpExit == nullptr || gui->mpReset == nullptr || gui->mpArrow == nullptr || gui->mpExit->mpParent == nullptr)
        {
            enhanced::Log("pause: the menu's rows aren't bound; no Options row");
            return;
        }
        s_menu.row0Y = gui->mpExit->mPositionY;
        auto copy = gui->duplicateInstance(gui->mpExit);
        if (copy == nullptr)
        {
            enhanced::Log("pause: could not duplicate i_exit; no Options row");
            return;
        }
        gui->mpExit->mpParent->addChild(copy);
        copy->setExecute(true);
        auto row = static_cast<mt::cGUIInstAnimation*>(copy);
        auto text = gui->getObjMessageGameFromIndex(row, 1);
        auto area = gui->getObjMessageGameFromIndex(row, 2);
        if (text == nullptr || area == nullptr)
        {
            row->setVisible(false);
            enhanced::Log("pause: the Options row has no text or area; no Options row");
            return;
        }
        s_menu.optionsRow = row;
        s_menu.optionsText = static_cast<game::gui::cGUIObjMessageGame*>(text);
        s_menu.optionsArea = area;
        auto gameGui = game::gui::sGameGUI::mpInstance;
        s_label = pm::OptionsLabel(gameGui != nullptr ? gameGui->getLanguageShortName() : nullptr);
        s_menu.optionsText->setMessage(s_label);
        Layout(gui, false);
        enhanced::Log("pause: Options row added (rows at y %.0f, %.0f apart)", s_menu.row0Y, uGUIPause::kRowSpacing);
    }

    void __fastcall Hook_GuiLoadEnd(uGUIPause* gui)
    {
        gui->onLoadEnd();
        enhanced::Guarded([&] { BindOptionsRow(gui); });
    }

    // --- Options -------------------------------------------------------------------------------------------------

    bool OptionsBusy()
    {
        return s_menu.step != pm::OptionsStep::Closed;
    }

    // Whether line 22 can be let run: no pause mode but the menu's stops it.
    bool OptionsLineFree()
    {
        using game::unit::sGameUnit;
        auto units = sGameUnit::mpInstance;
        if (units == nullptr)
            return false;
        uint32_t masks[sGameUnit::kPauseModes];
        for (int mode = 0; mode < sGameUnit::kPauseModes; mode++)
            masks[mode] = sGameUnit::sPauseMasks[mode].mNoMove;
        return pm::LineFreeOfOtherModes(units->mPauseModes, masks, sGameUnit::kPauseModes, kPauseMode, kOptionsLine);
    }

    bool OptionsAvailable()
    {
        auto sub = game::gui::sSubMenu::m_instance;
        pm::OptionsState s{};
        s.haveManager = sub != nullptr && sub->mpOption != nullptr;
        s.managerState = s.haveManager ? sub->mpOption->mState : -1;
        s.subMenuMode = sub != nullptr ? sub->mMode : -1;
        s.roomPhase = RoomPhase();
        s.lineFree = OptionsLineFree();
        return s_menu.optionsRow != nullptr && pm::OptionsAvailable(s);
    }

    // Lets move line 22 run while the Options are open, unless a pause mode other than the menu's stops it too.
    void ReleaseOptionsLine()
    {
        auto units = game::unit::sGameUnit::mpInstance;
        if (units == nullptr || !OptionsLineFree())
            return;
        units->mLines[kOptionsLine].mFlags &= ~game::unit::sGameUnit::kLineNoMove;
        s_menu.lineReleased = true;
    }

    game::gui::uGUIFade* ScreenFade()
    {
        auto fade = game::gui::sFade::m_instance;
        return fade != nullptr ? fade->mpGUIFade : nullptr;
    }

    // Gives line 22 back to the pause modes.
    void RestoreOptionsLine()
    {
        auto units = game::unit::sGameUnit::mpInstance;
        if (units != nullptr && s_menu.lineReleased)
            units->holdLine(kOptionsLine, false);
        s_menu.lineReleased = false;
    }

    void ShowRowHelp(uGUIPause* gui)
    {
        switch (pm::RowAt(s_menu.cursor, s_menu.withOptions))
        {
        case pm::Row::Back:
            gui->setMessage(gui->mpHelp, 0, uGUIPause::kHelpBack);
            break;
        case pm::Row::Options:
            gui->setMessage(gui->mpHelp, pm::kHelpGroup, pm::kHelpOptions);
            break;
        case pm::Row::Quit:
            gui->setMessage(gui->mpHelp, 0, uGUIPause::kHelpQuit);
            break;
        }
    }

    void MoveCursor(uGUIPause* gui, int cursor)
    {
        s_menu.cursor = cursor;
        gui->mCursor = pm::GameCursor(pm::RowAt(cursor, s_menu.withOptions));
        gui->mpArrow->setPositionY(pm::RowY(s_menu.arrow0Y, uGUIPause::kRowSpacing, cursor));
        ShowRowHelp(gui);
    }

    // Options chosen: the menu hidden, the screen to black; the manager starts once it is (StepOptions). False when
    // they can't open now.
    bool OpenOptions(uGUIPause* gui)
    {
        // Checked again: the rows were laid out when the menu opened.
        if (!OptionsAvailable())
        {
            enhanced::Log("pause: Options can't open now (the manager is busy, or a pause mode holds move line 22)");
            return false;
        }
        s_menu.manager = game::gui::sSubMenu::m_instance->mpOption;
        s_menu.step = pm::OptionsStep::FadingOut;
        gui->mUnitFlags &= ~uGUIPause::kUnitDrawn;
        ReleaseOptionsLine();
        if (auto fade = ScreenFade())
            fade->startBlackOutFromCurrent(pm::kFadeSeconds);
        return true;
    }

    void StartManager()
    {
        auto manager = s_menu.manager;
        // As the status screen does when the inventory opens (0x5D8315): the manager moves and draws.
        constexpr uint32_t kBits = game::gui::uOptionManager::kUnitActive | game::gui::uOptionManager::kUnitDrawn;
        s_menu.managerFlagsAdded = kBits & ~manager->mUnitFlags;
        manager->mUnitFlags |= kBits;
        manager->start();
        enhanced::Log("pause: Options opened");
    }

    // Our manager flags off again. Not while it still runs: its Quit Game closes the pause menu first (state 0x15),
    // then goes to the title in state 0x16, which needs it to move. The next game's sSubMenu::initialize makes a new
    // one anyway.
    void ReleaseManager()
    {
        if (s_menu.manager != nullptr && s_menu.manager->mState == 0)
            s_menu.manager->mUnitFlags &= ~s_menu.managerFlagsAdded;
        s_menu.managerFlagsAdded = 0;
    }

    // What the menu's state 5 (phaseGameReset, 0x5CC9B0) does for the sound, when it can't run: the BGM and ambience
    // volumes back over its fade time, the paused sounds resumed and the queued ones played.
    void RestoreSound(uGUIPause* gui)
    {
        auto sound = game::sound::sBH0Sound::mpInstance;
        auto main = mt::sMain::mpInstance;
        if (sound == nullptr || main == nullptr)
            return;
        float fadeTime = gui != nullptr ? gui->mFadeTime : 0.0f;
        sound->DemoMasterVolReset(pm::VolumeFadeFrames(fadeTime, main->mFps));
        if (sound->mPaused != 0)
            sound->resumeSound(false);
    }

    // The Options' steps, each frame while they are busy: `gui` is the menu (it moves), `pause` is still open.
    void StepOptions(uGUIPause* gui, bool pauseOpen)
    {
        auto fade = ScreenFade();
        pm::OptionsFrame f{};
        f.pauseOpen = pauseOpen;
        f.haveFade = fade != nullptr;
        f.fadeDone = fade != nullptr && fade->mFadeDone != 0;
        f.managerEnded = s_menu.step == pm::OptionsStep::Open && (s_menu.manager->isEnd() || s_menu.manager->mState == 0);
        auto r = pm::NextOptionsStep(s_menu.step, f);
        s_menu.step = r.step;
        switch (r.action)
        {
        case pm::OptionsAction::None:
            break;
        case pm::OptionsAction::StartManager:
            StartManager();
            break;
        case pm::OptionsAction::FadeIn:
            ReleaseManager();
            if (fade != nullptr)
                fade->startBlackIn(pm::kFadeSeconds);
            gui->mUnitFlags |= uGUIPause::kUnitDrawn;
            MoveCursor(gui, s_menu.cursor);
            enhanced::Log("pause: Options closed (back to the pause menu)");
            break;
        case pm::OptionsAction::Done:
            RestoreOptionsLine();
            s_menu.manager = nullptr;
            break;
        case pm::OptionsAction::PauseClosed:
        {
            bool quit = s_menu.manager != nullptr && s_menu.manager->mQuit != 0;
            RestoreOptionsLine();
            ReleaseManager();
            s_menu.manager = nullptr;
            RestoreSound(s_menu.gui);
            // The title fades in by itself; else the screen would stay black.
            if (!quit && fade != nullptr)
                fade->startBlackIn(pm::kFadeSeconds);
            enhanced::Log("pause: Options closed (the pause menu was closed%s); volume and sounds back",
                          quit ? " by their Quit Game" : "");
            break;
        }
        }
        if (OptionsBusy())
            ReleaseOptionsLine();
    }

    // The game's menu input (0x5CCC60) for three rows.
    void Input(uGUIPause* gui)
    {
        auto pad = game::pad::sGamePad::mpInstance;
        if (pad == nullptr)
            return;
        uint32_t trigger = gui->getPadTrigger();
        if ((trigger & (pad->mCancelMask | kPadStart)) != 0)
        {
            gui->SC_FXReq(kSoundCancel);
            gui->mState = uGUIPause::kStateClose;
            gui->mStep = 0;
            return;
        }

        int rows = pm::RowCount(s_menu.withOptions);
        int chosen = -1;
        if ((trigger & pad->mConfirmMask) != 0)
        {
            chosen = s_menu.cursor;
        }
        else if (uint32_t repeat = gui->getPadRepeat(); (repeat & (kRepeatUp | kRepeatDown)) != 0)
        {
            int delta = (repeat & kRepeatUp) != 0 ? -1 : 1;
            MoveCursor(gui, pm::StepCursor(s_menu.cursor, delta, rows));
            gui->SC_FXReq(kSoundCursor);
            return;
        }
        else if (gui->isMouseClick())
        {
            mt::cGUIInstAnimation* insts[3] = {gui->mpExit, s_menu.optionsRow, gui->mpReset};
            mt::cGUIObject* areas[3] = {gui->mpExitArea, s_menu.optionsArea, gui->mpResetArea};
            for (int i = 0; i < 3; i++)
            {
                int row = i == 2 ? rows - 1 : i;
                if (insts[i] == nullptr || areas[i] == nullptr || (i == 1 && !s_menu.withOptions))
                    continue;
                if (!gui->isMouseOn(insts[i], areas[i], 1))
                    continue;
                if (row == s_menu.cursor)
                {
                    chosen = row;
                }
                else
                {
                    MoveCursor(gui, row);
                    gui->SC_FXReq(kSoundCursor);
                }
                break;
            }
        }
        if (chosen < 0)
            return;

        auto row = pm::RowAt(chosen, s_menu.withOptions);
        if (row != pm::Row::Options)
            gui->SC_FXReq(kSoundDecide);
        switch (row)
        {
        case pm::Row::Back:
            // As the game's Back: the pause key's grace, then closing.
            if (auto pause = game::pause::sGamePause::m_instance)
                pause->mPauseGrace = 1;
            gui->mCursor = 0;
            gui->mState = uGUIPause::kStateClose;
            gui->mStep = 0;
            break;
        case pm::Row::Quit:
            gui->mCursor = 1;
            gui->mState = uGUIPause::kStateQuitDialog;
            gui->mStep = 0;
            break;
        case pm::Row::Options:
            if (OpenOptions(gui))
                gui->SC_FXReq(kSoundDecide);
            break;
        }
    }

    // After the game's state 1 (the arrow on row 0, Back's help line): this opening's rows.
    void Started(uGUIPause* gui)
    {
        s_menu.arrow0Y = gui->mpArrow->mPositionY;
        s_menu.withOptions = OptionsAvailable();
        s_menu.cursor = 0;
        Layout(gui, s_menu.withOptions);
    }

    bool Ours(uGUIPause* gui)
    {
        return gui == s_menu.gui && s_menu.optionsRow != nullptr;
    }

    void GuiMove(uGUIPause* gui)
    {
        if (Ours(gui) && OptionsBusy())
        {
            static_cast<game::gui::uGameGUI*>(gui)->move();
            auto pause = game::pause::sGamePause::m_instance;
            StepOptions(gui, pause != nullptr && pause->mState == 1);
            return;
        }

        if (Ours(gui) && gui->mState == uGUIPause::kStateInput && s_menu.withOptions)
        {
            static_cast<game::gui::uGameGUI*>(gui)->move();
            if (gui->mLoaded != 0)
                Input(gui);
            return;
        }

        int before = gui->mState;
        if (Ours(gui) && before == uGUIPause::kStateStart && s_menu.lineReleased)
            RestoreOptionsLine();
        gui->move();
        // The first opening loads the GUI: onLoadEnd (and our row) comes inside this move, and so does state 1.
        if (Ours(gui) && before == uGUIPause::kStateStart && gui->mState != uGUIPause::kStateStart)
            Started(gui);
    }

    void __fastcall Hook_GuiMove(uGUIPause* gui)
    {
        bool done = false;
        enhanced::Guarded([&] {
            GuiMove(gui);
            done = true;
        });
        if (!done)
        {
            // A fault in ours: leave the menu to the game from now on.
            s_menu.optionsRow = nullptr;
        }
    }

    // The player's own Quit Game (the menu's Yes sets uGUIPause::mResult 1, and updateGamePause goes to the title once the
    // menu is done; the Options' Quit Game: configsave.cpp), for co-op: a guest that quits leaves the session.
    volatile LONG s_playerQuitMs; // NowMs of the last Quit Game (0: none since it was taken)

    void __fastcall Hook_PauseMove(game::pause::sGamePause* pause)
    {
        enhanced::Guarded([&] {
            CheckEsc(pause);
            if (pause->mState == 1 && pause->mpGUI != nullptr && pause->mpGUI->mResult == 1)
                enhanced::NotePlayerQuit();
        });
        pause->move();
        enhanced::Guarded([&] {
            // The menu closed under the Options (their Quit Game: sGamePause::forceDisableGamePause, then the title).
            // The menu's move may not run any more, so ours ends here too.
            if (OptionsBusy() && pause->mState != 1)
                StepOptions(nullptr, false);
        });
        enhanced::DeathReloadFrame();
    }
}

namespace enhanced
{
    void NotePlayerQuit()
    {
        LONG now = static_cast<LONG>(GetTickCount());
        if (now == 0)
            now = 1;
        if (InterlockedCompareExchange(&s_playerQuitMs, now, 0) == 0)
            Log("pause: Quit Game chosen (to the title)");
    }

    bool TakePlayerQuit()
    {
        LONG at = InterlockedExchange(&s_playerQuitMs, 0);
        // The title comes a few seconds after the choice (the fade, the title's load); an old one is no quit of this game.
        return at != 0 && static_cast<DWORD>(GetTickCount() - static_cast<DWORD>(at)) < 60000;
    }

    void InstallPauseMenu()
    {
        if (!SlotHolds(kPauseMoveSlot, kPauseMove) || !SlotHolds(kGuiMoveSlot, kGuiMove) ||
            !SlotHolds(kGuiLoadEndSlot, kGuiLoadEnd))
        {
            Log("pause: unexpected code; Esc and the Options row not installed");
            return;
        }
        if (!RedirectSlot(kGuiLoadEndSlot, kGuiLoadEnd, CodeAddress(&Hook_GuiLoadEnd)))
        {
            Log("pause: could not write 0x%08X; not installed", static_cast<unsigned>(kGuiLoadEndSlot));
            return;
        }
        if (!RedirectSlot(kGuiMoveSlot, kGuiMove, CodeAddress(&Hook_GuiMove)))
        {
            RedirectSlot(kGuiLoadEndSlot, CodeAddress(&Hook_GuiLoadEnd), kGuiLoadEnd);
            Log("pause: could not write 0x%08X; not installed", static_cast<unsigned>(kGuiMoveSlot));
            return;
        }
        if (!RedirectSlot(kPauseMoveSlot, kPauseMove, CodeAddress(&Hook_PauseMove)))
        {
            RedirectSlot(kGuiMoveSlot, CodeAddress(&Hook_GuiMove), kGuiMove);
            RedirectSlot(kGuiLoadEndSlot, CodeAddress(&Hook_GuiLoadEnd), kGuiLoadEnd);
            Log("pause: could not write 0x%08X; not installed", static_cast<unsigned>(kPauseMoveSlot));
            return;
        }
        s_installed = true;
        Log("pause: Esc and Options hooks: ok");
    }

    bool PauseMenuInstalled()
    {
        return s_installed;
    }

    void SetPauseEscBlocker(PauseEscBlocker blocker)
    {
        s_escBlocker = blocker;
    }

    bool PauseMenuOptionsBusy()
    {
        return OptionsBusy();
    }

    void PauseMenuReport(char* out, size_t size)
    {
        auto pause = game::pause::sGamePause::m_instance;
        int state = pause != nullptr ? pause->mState : -1;
        int gui = pause != nullptr && pause->mpGUI != nullptr ? pause->mpGUI->mState : -1;
        auto manager = game::gui::sSubMenu::m_instance != nullptr ? game::gui::sSubMenu::m_instance->mpOption : nullptr;
        std::snprintf(out, size, "pause %d gui %d row %d/%d opt %d mgr %d phase %d", state, gui, s_menu.cursor,
                      pm::RowCount(s_menu.withOptions), static_cast<int>(s_menu.step),
                      manager != nullptr ? manager->mState : -1, RoomPhase());
    }
}
