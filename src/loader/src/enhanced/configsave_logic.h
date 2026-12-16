#pragma once
// The decisions of the config.ini save (configsave.cpp): when the Options menu has closed, and whether the settings
// changed since config.ini was last written. No game or Windows calls, so test/configsave_test.cpp runs them anywhere.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace enhanced::configsave
{
    // uOptionManager::mState: 0 closed, 1..0x14 the list and its pages, 0x15 closing, 0x16 going to the title after
    // Quit Game.
    inline constexpr int32_t kManagerClosed = 0;
    inline constexpr int32_t kManagerClosing = 0x15;
    inline constexpr int32_t kManagerQuitToTitle = 0x16;

    enum class OptionsEvent
    {
        None,
        Opened, // a manager moved with its menu open
        Closed, // that menu closed (mState 0x15 finished: back to 0, or 0x16 after Quit Game)
    };

    // The Options menu being watched. The title, the status screen and the pause menu each have a manager (the last two
    // share sSubMenu's); one is open at a time.
    struct OptionsWatch
    {
        const void* manager = nullptr;
        bool open = false;
    };

    inline bool IsMenuOpen(int32_t state)
    {
        return state != kManagerClosed && state != kManagerQuitToTitle;
    }

    // After a manager's move: its mState now. Only the open manager is followed: other managers may move closed in the
    // same frame (after Quit Game the old in-game manager keeps moving in 0x16 until the next game's sSubMenu replaces
    // it), and they must not make the watch forget the open one. A manager that opens while another is followed takes
    // over (one released while open, as a new game's sSubMenu replaces the old, is forgotten).
    inline OptionsEvent StepOptionsWatch(OptionsWatch& w, const void* manager, int32_t state)
    {
        if (IsMenuOpen(state))
        {
            if (w.open && w.manager == manager)
                return OptionsEvent::None;
            w.manager = manager;
            w.open = true;
            return OptionsEvent::Opened;
        }
        if (w.open && w.manager == manager)
        {
            w.open = false;
            return OptionsEvent::Closed;
        }
        return OptionsEvent::None;
    }

    // One sApp item's value as saveItem would write it: its type, and the value's bits (a double's bits for kReal).
    struct ItemValue
    {
        uint8_t type = 0;
        uint64_t bits = 0;

        bool operator==(const ItemValue& o) const { return type == o.type && bits == o.bits; }
        bool operator!=(const ItemValue& o) const { return !(*this == o); }
    };

    // How many items differ between two snapshots (items only one of them has count as changed).
    inline size_t CountChanged(const std::vector<ItemValue>& before, const std::vector<ItemValue>& after)
    {
        size_t common = std::min(before.size(), after.size());
        size_t changed = std::max(before.size(), after.size()) - common;
        for (size_t i = 0; i < common; i++)
            if (before[i] != after[i])
                changed++;
        return changed;
    }

    // What the game thread does this frame. The baseline is what config.ini holds as far as we know: the items at the
    // first frame (the game wrote them all just before its frame loop), then what each write of ours wrote.
    enum class Action
    {
        None,
        TakeBaseline, // no baseline yet: snapshot the items
        Compare,      // an Options menu closed: snapshot, and write config.ini if it differs from the baseline (always
                      // without one)
    };

    // closed: an Options menu closed since the last frame (its move runs on a job thread and only reports it).
    // exiting: the game is closing and has written config.ini itself (sApp::run, after WM_QUIT), and is about to
    // delete the items: nothing is read or written any more.
    inline Action NextAction(bool closed, bool haveBaseline, bool exiting)
    {
        if (exiting)
            return Action::None;
        if (closed)
            return Action::Compare;
        return haveBaseline ? Action::None : Action::TakeBaseline;
    }
}
