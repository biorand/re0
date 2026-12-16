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
        OptionsState s{true, 0, 13, kPhaseMain};
        CHECK(OptionsAvailable(s));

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
    LabelsByLanguage();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("pausemenu_test: ok\n");
    return 0;
}
