#pragma once

// Co-op and the loader's pause menu and death reload (pausemenu.cpp, deathreload.cpp; Pause-Menu wiki page, "Co-op").
// No game code here (coop_sync_test).
//
// * Esc opens the pause menu in plain play. In co-op the co-op code also presses Esc itself (StoryPressEsc: closing a
//   menu for an interrupt or an event, skipping a movie after a vote, the title's attract demo): such a press may land
//   in the main phase (the menu closed one frame before, the movie ended), and must not open the pause menu. The
//   player's own Esc during a synced event, the opening or the start caption is a skip vote and never reaches the game
//   (story_glue.cpp's input filter), so the pause menu doesn't see it.
// * A game over is shared: both PCs show "You are dead" and go to the title. The host reloads its last save (the slot
//   it loaded or saved last) through the title's Load Game path, and co-op's Load Game in step (M19) makes the guest
//   load the same record and both start at the caption together. The guest never reloads by itself: its game follows
//   the host's. From its game over the guest's title is kept hidden until the host's word (DeathReload, sent at the
//   host's exit from the game over: it reloads, or it doesn't); if the host has no slot or its load fails, both titles
//   open their menus as before.

#include <cstdint>

namespace enhanced::coop::death
{
    // Why the pause menu doesn't open on this Esc, or nullptr.
    struct EscState
    {
        bool session = false;          // a co-op session (configured or invited)
        bool injecting = false;        // the co-op code presses Esc now (StoryInjectingInput)
        bool remoteGameOver = false;   // the other player's game over waits to start here
    };

    inline const char* EscBlockedBy(const EscState& s)
    {
        if (!s.session)
            return nullptr;
        if (s.injecting)
            return "co-op: an Esc the co-op code pressed (closing a menu or skipping)";
        if (s.remoteGameOver)
            return "co-op: the other player's game over starts";
        return nullptr;
    }

    // Whether this PC may reload its last save after a game over, asked at the game over's exit.
    struct ReloadState
    {
        bool session = false;        // a co-op session (configured or invited)
        bool host = false;           // this PC hosts it
        bool connected = false;      // the other player is connected
        bool follows = false;        // the guest can follow the host's Load Game (sync and join on)
        bool gameFromRecord = false; // this game was loaded from a co-op save record (LoadRecord), not from a slot here
    };

    inline const char* ReloadBlockedBy(const ReloadState& s)
    {
        if (!s.session)
            return nullptr;
        // Its tracked slot is the spare slot the record was put in, not a save of this PC.
        if (s.gameFromRecord)
            return "co-op: this game was loaded from a co-op save record, not from a slot of this PC";
        if (!s.host)
            return "co-op: the guest's game follows the host's (the host reloads its last save)";
        if (s.connected && !s.follows)
            return "co-op: the guest can't follow a Load Game in this session (sync or join off)";
        return nullptr;
    }

    // DeathReload (0x19B), host -> guest, laid out as NewGameAck: serial, reloading (1 the host reloads its last save,
    // 0 it doesn't (no slot) or its load failed: the title opens its menu).

    // Guest: the title stays hidden after a shared game over: from this game's game over (or the host's DeathReload(1))
    // until this game leaves the title for the followed load, the host says it doesn't reload, the connection drops or
    // kHoldMs pass (the title then opens its menu, as without the reload). The guest's game over can reach its title
    // seconds before the host's exit decides (seen: 7 s, the guest's game over started from its inventory).
    // Second PC acceptance (16 Dec 2026): the host's word comes at the end of its "You are dead", which counts frames:
    // at ~5 fps that was 45 s after the game over, past the 30 s the hold had, and the guest's title would have opened
    // its menu and asked the host for its game while it reloaded (the hard resync the hold is there for). Now the hold
    // waits kWordMs for the host's word while connected (a host that hangs drops the connection), then kHoldMs for the
    // followed load.
    class TitleHold
    {
    public:
        static constexpr uint64_t kHoldMs = 30000;  // after the host's "reloading": its Load Game comes
        static constexpr uint64_t kWordMs = 120000; // from this game's game over to the host's word

        enum class End : uint8_t
        {
            None,
            Loaded,       // this game left the title (the followed load started)
            HostNoReload, // the host doesn't reload (no slot), or its load failed: its title opens its menu
            Disconnected,
            TimedOut,
        };

        // This game's shared game over started (the host's word comes at its exit from it).
        void OnGameOver(uint64_t now)
        {
            m_on = true;
            m_sawTitle = false;
            m_word = false;
            m_sinceMs = now;
            m_end = End::None;
        }

        void OnHost(bool reloading, uint64_t now)
        {
            if (reloading)
            {
                m_on = true;
                m_sawTitle = false;
                m_word = true;
                m_sinceMs = now;
                m_end = End::None;
            }
            else if (m_on)
            {
                m_on = false;
                m_end = End::HostNoReload;
            }
        }

        // Each frame: whether the title is held now. `onTitle`: the title is this game's area.
        bool Update(bool connected, bool onTitle, uint64_t now)
        {
            if (!m_on)
                return false;
            End end = End::None;
            if (!connected)
                end = End::Disconnected;
            else if (now - m_sinceMs > (m_word ? kHoldMs : kWordMs))
                end = End::TimedOut;
            else if (onTitle)
                m_sawTitle = true;
            else if (m_sawTitle)
                end = End::Loaded;
            // Still in the game over (not on the title yet): nothing to hide.
            if (end != End::None)
            {
                m_on = false;
                m_end = end;
                return false;
            }
            return true;
        }

        bool On() const { return m_on; }
        // Why the last hold ended (None while it holds or before any); read once with TakeEnd for the log.
        End TakeEnd()
        {
            End e = m_end;
            m_end = End::None;
            return e;
        }
        void Reset()
        {
            m_on = false;
            m_end = End::None;
        }

    private:
        bool m_on = false;
        bool m_sawTitle = false;
        bool m_word = false; // the host said it reloads: kHoldMs from then
        uint64_t m_sinceMs = 0;
        End m_end = End::None;
    };

    inline const char* EndName(TitleHold::End e)
    {
        switch (e)
        {
        case TitleHold::End::None: return "none";
        case TitleHold::End::Loaded: return "the followed load started";
        case TitleHold::End::HostNoReload: return "the host doesn't reload, or its load failed";
        case TitleHold::End::Disconnected: return "disconnected";
        case TitleHold::End::TimedOut: return "no word from the host in 120 s, or no load 30 s after it";
        }
        return "?";
    }
}
