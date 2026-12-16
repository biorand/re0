#pragma once

// The pause menu's rules (pausemenu.cpp), without game code, so they are tested natively (pausemenu_test.cpp).

#include <cstdint>

namespace enhanced::pausemenu
{
    // Room phases (cRoomPhaseManager::mPhase).
    constexpr int kPhaseMain = 1;
    // sGamePause::mState.
    constexpr int kPauseClosed = 0;
    // sSubMenu::mMode: its own Options.
    constexpr int kSubMenuOptions = 9;

    // What decides whether Esc opens the pause menu this frame.
    struct EscState
    {
        bool escPressed;   // Esc went down this frame (sKeyboard trigger)
        int pauseState;    // sGamePause::mState
        bool keyEnabled;   // sGamePause::mKeyEnabled: the game reads its own pause key now
        bool inGame;       // a room runs (sRoomControl)
        int roomPhase;     // its current phase
        int subMenuMode;   // sSubMenu::mMode (-1 without one)
    };

    // Esc opens the pause menu only in plain play: the menu closed and its key read, the room in its main phase (no
    // inventory, map, message, event, door, death), and the status screen not in its Options. Everywhere else Esc
    // keeps its meaning (Cancel in menus and dialogs, skipping movies and events). The game's own checks
    // (sGamePause::isPossibleGamePause, through enableGamePause) still apply after this.
    inline bool EscOpensPause(const EscState& s)
    {
        return s.escPressed && s.pauseState == kPauseClosed && s.keyEnabled && s.inGame && s.roomPhase == kPhaseMain &&
               s.subMenuMode != kSubMenuOptions;
    }

    // The rows. Without Options (it can't open), the game's two rows.
    enum class Row
    {
        Back,
        Options,
        Quit,
    };

    inline int RowCount(bool withOptions)
    {
        return withOptions ? 3 : 2;
    }

    inline Row RowAt(int cursor, bool withOptions)
    {
        if (cursor <= 0)
            return Row::Back;
        if (withOptions && cursor == 1)
            return Row::Options;
        return Row::Quit;
    }

    // The game's cursor (uGUIPause::mCursor, 0 Back, 1 Quit Game) for a row of ours, for the game's states that read it.
    inline int GameCursor(Row row)
    {
        return row == Row::Quit ? 1 : 0;
    }

    // Up (delta -1) or Down (+1), wrapping as the game's two rows do (0x5CCD31, 0x5CCD5F).
    inline int StepCursor(int cursor, int delta, int rows)
    {
        if (rows <= 0)
            return 0;
        int next = (cursor + delta) % rows;
        return next < 0 ? next + rows : next;
    }

    // A row's y, from row 0's (i_exit) and the spacing (40).
    inline float RowY(float row0Y, float spacing, int index)
    {
        return row0Y + spacing * static_cast<float>(index);
    }

    // Where the game's rows go: i_exit stays row 0; Options is row 1 and Quit Game row 2 with Options, else Quit Game
    // is row 1 (the game's place) and Options is hidden.
    struct Layout
    {
        int quitRow;
        bool optionsVisible;
    };

    inline Layout LayoutFor(bool withOptions)
    {
        return withOptions ? Layout{2, true} : Layout{1, false};
    }

    // Whether Options can open from the pause menu: the menu was opened over the room's main phase (pause mode 6
    // keeps move line 22 stopped, and only line 22 is let run while Options is open; over the map or a message their
    // own GUIs on that line would run too), and the status screen's Options manager is free.
    struct OptionsState
    {
        bool haveManager;   // sSubMenu::mpOption exists
        int managerState;   // its mState (0 closed)
        int subMenuMode;    // sSubMenu::mMode
        int roomPhase;      // the room's current phase
    };

    inline bool OptionsAvailable(const OptionsState& s)
    {
        return s.haveManager && s.managerState == 0 && s.subMenuMode != kSubMenuOptions && s.roomPhase == kPhaseMain;
    }

    // The language's word for the row (the game's text is pictures in the title's Options; its words are in every
    // language's font: checked against the game's messages). short name: sGameGUI::getLanguageShortName.
    inline const char* OptionsLabel(const char* lang)
    {
        struct Word
        {
            const char* lang;
            const char* text;
        };
        static const Word kWords[] = {
            {"fre", "<CNTR>Options"},
            {"ger", "<CNTR>Optionen"},
            {"ita", "<CNTR>Opzioni"},
            {"spa", "<CNTR>Opciones"},
            {"jpn", "<CNTR>\xE3\x82\xAA\xE3\x83\x97\xE3\x82\xB7\xE3\x83\xA7\xE3\x83\xB3"}, // オプション
            {"chS", "<CNTR>\xE9\x80\x89\xE9\xA1\xB9"},                                     // 选项
            {"chT", "<CNTR>\xE9\x81\xB8\xE9\xA0\x85"},                                     // 選項
        };
        if (lang != nullptr)
        {
            for (const auto& w : kWords)
            {
                const char* a = w.lang;
                const char* b = lang;
                while (*a != '\0' && *a == *b)
                {
                    a++;
                    b++;
                }
                if (*a == '\0' && *b == '\0')
                    return w.text;
            }
        }
        return "<CNTR>Options";
    }

    // The help line of the Options row: the status screen's own ("Change settings", message_status_msg 3).
    constexpr int kHelpGroup = 7;
    constexpr int kHelpOptions = 3;
}
