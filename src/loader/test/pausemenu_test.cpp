// The pause menu's rules (src/enhanced/pausemenu_logic.h): when Esc opens the menu, its rows and cursor, and when
// Options can open from it.
#include "enhanced/pausemenu_logic.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace enhanced::pausemenu;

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

    EscState Play()
    {
        EscState s{};
        s.escPressed = true;
        s.pauseState = kPauseClosed;
        s.keyEnabled = true;
        s.inGame = true;
        s.roomPhase = kPhaseMain;
        s.subMenuMode = 13;
        return s;
    }

    void EscOpensOnlyInPlay()
    {
        CHECK(EscOpensPause(Play()));

        EscState s = Play();
        s.escPressed = false;
        CHECK(!EscOpensPause(s));

        // The menu already open (Esc is its Cancel then) or waiting for the window.
        s = Play();
        s.pauseState = 1;
        CHECK(!EscOpensPause(s));
        s.pauseState = 2;
        CHECK(!EscOpensPause(s));

        // The game doesn't read its own pause key now.
        s = Play();
        s.keyEnabled = false;
        CHECK(!EscOpensPause(s));

        // The title and the other areas.
        s = Play();
        s.inGame = false;
        CHECK(!EscOpensPause(s));

        // Other room phases keep Esc: the inventory (5), the map (11), a message (2), an event (13), a movie (12),
        // a door (4), the death (14).
        for (int phase : {2, 4, 5, 11, 12, 13, 14})
        {
            s = Play();
            s.roomPhase = phase;
            CHECK(!EscOpensPause(s));
        }

        // The status screen's Options.
        s = Play();
        s.subMenuMode = kSubMenuOptions;
        CHECK(!EscOpensPause(s));
    }

    void RowsWithAndWithoutOptions()
    {
        CHECK(RowCount(true) == 3);
        CHECK(RowCount(false) == 2);

        CHECK(RowAt(0, true) == Row::Back);
        CHECK(RowAt(1, true) == Row::Options);
        CHECK(RowAt(2, true) == Row::Quit);
        CHECK(RowAt(0, false) == Row::Back);
        CHECK(RowAt(1, false) == Row::Quit);

        // The game's cursor for its own states (the Quit dialog reads it).
        CHECK(GameCursor(Row::Back) == 0);
        CHECK(GameCursor(Row::Options) == 0);
        CHECK(GameCursor(Row::Quit) == 1);

        Layout with = LayoutFor(true);
        CHECK(with.quitRow == 2 && with.optionsVisible);
        Layout without = LayoutFor(false);
        CHECK(without.quitRow == 1 && !without.optionsVisible);

        CHECK(RowY(420.0f, 40.0f, 0) == 420.0f);
        CHECK(RowY(420.0f, 40.0f, 2) == 500.0f);
    }

    void CursorWraps()
    {
        CHECK(StepCursor(0, 1, 3) == 1);
        CHECK(StepCursor(2, 1, 3) == 0);
        CHECK(StepCursor(0, -1, 3) == 2);
        CHECK(StepCursor(1, -1, 2) == 0);
        CHECK(StepCursor(0, -1, 2) == 1);
        CHECK(StepCursor(5, 0, 0) == 0);
    }

    void OptionsOnlyOverTheMainPhase()
    {
        OptionsState s{true, 0, 13, kPhaseMain, true};
        CHECK(OptionsAvailable(s));

        // Another pause mode stops line 22 too: it can't be let run.
        OptionsState lineHeld = s;
        lineHeld.lineFree = false;
        CHECK(!OptionsAvailable(lineHeld));

        OptionsState noManager = s;
        noManager.haveManager = false;
        CHECK(!OptionsAvailable(noManager));

        OptionsState busy = s;
        busy.managerState = 3;
        CHECK(!OptionsAvailable(busy));

        OptionsState statusOptions = s;
        statusOptions.subMenuMode = kSubMenuOptions;
        CHECK(!OptionsAvailable(statusOptions));

        // The pause opened over the map or a message (Start and Alt open it there).
        for (int phase : {2, 3, 11})
        {
            OptionsState over = s;
            over.roomPhase = phase;
            CHECK(!OptionsAvailable(over));
        }
    }

    void LineFreeOfOtherModesOnly()
    {
        // The game's first masks (0xDB5EF0): 3 and 13 stop line 22, as 6 (the pause menu's) does.
        const uint32_t masks[14] = {0x1381BE00, 0x2003E00, 0xBE00, 0xBFFFFFFF, 0x1180BE00, 0, 0x9FEFFF7E,
                                    0xBE00, 0x13800000, 0x1880BE80, 0x1380BE00, 0x81, 0x10800000, 0x60400000};
        CHECK(LineFreeOfOtherModes(1u << 6, masks, 14, 6, 22));                     // the pause menu alone
        CHECK(LineFreeOfOtherModes(1u << 6 | 1u << 7 | 1u << 8, masks, 14, 6, 22)); // the inventory's and map's modes
        CHECK(!LineFreeOfOtherModes(1u << 6 | 1u << 3, masks, 14, 6, 22));          // the join freeze
        CHECK(!LineFreeOfOtherModes(1u << 6 | 1u << 13, masks, 14, 6, 22));
        CHECK(LineFreeOfOtherModes(0, masks, 14, 6, 22));
        // Its own mode doesn't count; modes past the table are ignored.
        CHECK(LineFreeOfOtherModes(1u << 6 | 1u << 20, masks, 14, 6, 22));
        CHECK(!LineFreeOfOtherModes(1u << 6, masks, 14, 3, 22));
    }

    OptionsFrame Frame(bool pauseOpen, bool fadeDone, bool managerEnded)
    {
        OptionsFrame f{};
        f.pauseOpen = pauseOpen;
        f.haveFade = true;
        f.fadeDone = fadeDone;
        f.managerEnded = managerEnded;
        return f;
    }

    void OptionsFadeSteps()
    {
        // Closed does nothing, whatever happens.
        auto r = NextOptionsStep(OptionsStep::Closed, Frame(false, true, true));
        CHECK(r.step == OptionsStep::Closed && r.action == OptionsAction::None);

        // Fading out: the manager starts only once the screen is black.
        r = NextOptionsStep(OptionsStep::FadingOut, Frame(true, false, false));
        CHECK(r.step == OptionsStep::FadingOut && r.action == OptionsAction::None);
        r = NextOptionsStep(OptionsStep::FadingOut, Frame(true, true, false));
        CHECK(r.step == OptionsStep::Open && r.action == OptionsAction::StartManager);

        // Open: the fade's own state doesn't matter (the list fades by itself); its end fades back in.
        r = NextOptionsStep(OptionsStep::Open, Frame(true, false, false));
        CHECK(r.step == OptionsStep::Open && r.action == OptionsAction::None);
        r = NextOptionsStep(OptionsStep::Open, Frame(true, true, false));
        CHECK(r.step == OptionsStep::Open && r.action == OptionsAction::None);
        r = NextOptionsStep(OptionsStep::Open, Frame(true, true, true));
        CHECK(r.step == OptionsStep::FadingIn && r.action == OptionsAction::FadeIn);

        // Fading in: line 22 and the input come back once the fade is done.
        r = NextOptionsStep(OptionsStep::FadingIn, Frame(true, false, true));
        CHECK(r.step == OptionsStep::FadingIn && r.action == OptionsAction::None);
        r = NextOptionsStep(OptionsStep::FadingIn, Frame(true, true, true));
        CHECK(r.step == OptionsStep::Closed && r.action == OptionsAction::Done);

        // The pause menu closed under any step (the Options' Quit Game).
        for (auto step : {OptionsStep::FadingOut, OptionsStep::Open, OptionsStep::FadingIn})
        {
            r = NextOptionsStep(step, Frame(false, false, false));
            CHECK(r.step == OptionsStep::Closed && r.action == OptionsAction::PauseClosed);
        }

        // Without the fade's GUI, the fade steps end at once.
        OptionsFrame noFade = Frame(true, false, true);
        noFade.haveFade = false;
        CHECK(NextOptionsStep(OptionsStep::FadingOut, noFade).action == OptionsAction::StartManager);
        CHECK(NextOptionsStep(OptionsStep::FadingIn, noFade).action == OptionsAction::Done);
    }

    void VolumeFadeFramesAsTheGame()
    {
        CHECK(VolumeFadeFrames(0.5f, 60.0f) == 30);
        CHECK(VolumeFadeFrames(0.25f, 30.0f) == 7); // truncated, as cvttss2si
        CHECK(VolumeFadeFrames(0.0f, 60.0f) == 0);
        CHECK(VolumeFadeFrames(-1.0f, 60.0f) == 0);
        CHECK(VolumeFadeFrames(5000.0f, 60.0f) == 65535);
    }

    void LabelsByLanguage()
    {
        CHECK(std::strcmp(OptionsLabel("eng"), "<CNTR>Options") == 0);
        CHECK(std::strcmp(OptionsLabel("ger"), "<CNTR>Optionen") == 0);
        CHECK(std::strcmp(OptionsLabel("ita"), "<CNTR>Opzioni") == 0);
        CHECK(std::strcmp(OptionsLabel("spa"), "<CNTR>Opciones") == 0);
        CHECK(std::strcmp(OptionsLabel("fre"), "<CNTR>Options") == 0);
        CHECK(std::strcmp(OptionsLabel("jpn"), "<CNTR>\xE3\x82\xAA\xE3\x83\x97\xE3\x82\xB7\xE3\x83\xA7\xE3\x83\xB3") == 0);
        CHECK(std::strcmp(OptionsLabel("chS"), "<CNTR>\xE9\x80\x89\xE9\xA1\xB9") == 0);
        CHECK(std::strcmp(OptionsLabel("chT"), "<CNTR>\xE9\x81\xB8\xE9\xA0\x85") == 0);
        // Unknown or missing: English. A prefix is not a match.
        CHECK(std::strcmp(OptionsLabel("xyz"), "<CNTR>Options") == 0);
        CHECK(std::strcmp(OptionsLabel("ge"), "<CNTR>Options") == 0);
        CHECK(std::strcmp(OptionsLabel("gerx"), "<CNTR>Options") == 0);
        CHECK(std::strcmp(OptionsLabel(nullptr), "<CNTR>Options") == 0);
    }
}

int main()
{
    EscOpensOnlyInPlay();
    RowsWithAndWithoutOptions();
    CursorWraps();
    OptionsOnlyOverTheMainPhase();
    LineFreeOfOtherModesOnly();
    OptionsFadeSteps();
    VolumeFadeFramesAsTheGame();
    LabelsByLanguage();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("pausemenu_test: ok\n");
    return 0;
}
