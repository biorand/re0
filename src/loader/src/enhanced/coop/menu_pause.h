#pragma once

// Co-op M16: whether the inventory and the map pause the game (no game code here; coop_game_test).
//
// In single-player, opening the inventory (room phase 5, cRoomPhaseSubScreen, also the item-get
// and Files screens) or the map (phase 11, cRoomPhaseMap) pauses the game: the phase's enter turns
// sGameUnit pause modes 7 and 8 on, which stop every chara's move line (Co-op wiki, "Pausing").
// In co-op the other player's game goes on, so a pause on one PC only:
//   * freezes that room's enemies for both players when that PC runs their AI (the host);
//   * leaves the menu player's character standing while the other PC's enemies attack it, and
//     queued every enemy batch, hit and grab until the menu closed (M15: an inbox of 1023).
//
// The rule: a menu pauses this PC only while no other player plays in this player's room. With the
// other player in the room the game runs on, under the menu, on both PCs (enemies act, the menu
// player's character can be hit, and messages are taken in every frame). The rule is checked every
// frame: the other player coming in unpauses the menu, leaving pauses it again. Both players in
// menus in one room: neither pauses.
//
// An open, running menu is interrupted (paused, then closed with Esc) when its player dies, is
// grabbed, or the other player's death starts the game over: the death, the grab or the game over
// then play once the room is back in its main phase.
//
// The menu player's character gets no input while the menu is open (Step::blockPad): its think
// keeps running under a running menu (hits, grabs and deaths play), but it reads the game's dummy
// controls, as during a door. Before (16 Dec 2026), it read the keys the menu also read: held
// directions walked it about under the inventory, and the Action key that confirmed an item screen
// also took the item again from the think (sSubMenu::SubPict_Ready_Get, a pickup request whose item
// the screen's confirm then deleted: cRoomPhaseMain::move read the null item, 0x60905F).

#include <cstdint>

namespace enhanced::coop::menu
{
    // Room phases (sRoomControl +0xCC).
    constexpr int kPhaseMain = 1;
    constexpr int kPhaseMessage = 2;   // cRoomPhaseMessage: an examine message, the typewriter's question (pause modes 7, 12)
    constexpr int kPhaseSubScreen = 5; // inventory, Files, item get (the script op Sub)
    constexpr int kPhaseSave = 6;      // cRoomPhaseSave: the typewriter's save screen (enter 0x60B8C0: pause modes 7, 8)
    constexpr int kPhaseMap = 11;
    constexpr int kSubMenuClosed = 13; // sSubMenu +0x2C

    enum class Policy : uint8_t
    {
        Coop,   // the rule above (fixed for players)
        Always, // bot CoopTest 7: always pause (single-player behaviour)
        Never,  // bot CoopTest 7: never pause (the Q3 experiment)
    };

    enum class Kind : uint8_t
    {
        None,
        SubScreen,
        Map,
        Pause,   // the pause menu (sGamePause, pause mode 6 instead of 7 and 8)
        Message, // a message over the room (examine, the typewriter's question): modes 7 and 12
        Save,    // the typewriter's save screen: modes 7 and 8
    };

    // The sGameUnit pause modes (a mask of mode bits) a menu's phase turns on in its enter and off in its leave, and that
    // the rule turns off while the menu runs. The pause menu's is mode 6 (sGamePause, handled on its own).
    inline uint32_t PauseModesOf(Kind k)
    {
        switch (k)
        {
        case Kind::SubScreen:
        case Kind::Map:
        case Kind::Save: return (1u << 7) | (1u << 8);
        case Kind::Message: return (1u << 7) | (1u << 12);
        case Kind::Pause: return 1u << 6;
        case Kind::None: return 0;
        }
        return 0;
    }
    // Every mode a menu phase of the rule turns on (the safety net after a menu).
    inline constexpr uint32_t kMenuModes = (1u << 7) | (1u << 8) | (1u << 12);

    // The menu the room is in, if it was opened over the room's main phase (by the player or by a
    // script's Sub in the main phase). One pushed over an event (phase 13 below it) keeps the event's
    // pause: `below` is the phase under the current one (phase stack), -1 when there is none.
    //
    // `subMenuOpen`: sSubMenu (+0x2C mode, 13 = closed) still shows the menu. The inventory's phase
    // closes over several frames: its update turns modes 7 and 8 off when the sub-menu closes, then
    // fades out and pops the phase. A pause turned on again in those frames would outlive the phase
    // (seen in game: phase 1 with modes 7 and 8 on, every chara frozen), so those frames are no menu.
    //
    // `pauseMenuOpen`: the pause menu (sGamePause state 1). Before 16 Dec 2026 it paused this PC in co-op whatever the
    // other player did (pause mode 6): the host's enemies stood still for both, and a guest's enemy messages piled up
    // (161 after 5 s) and its hits all applied in the frame it closed. It follows the rule over the room's main phase,
    // and over an inventory or map of the rule (the window going inactive opens it over them: 0x6017E1); over an event
    // or a movie it keeps the event's pause.
    //
    // A message (phase 2) and the typewriter's save screen (phase 6) over the main phase are menus too (16 Dec 2026, open
    // items day): they paused their PC whatever the other player did, so the host's "There is a typewriter." or save
    // screen stopped the room's enemies for both players, and a guest's queued the enemy messages until it closed. The
    // script that opened one waits for it as before (the main phase, and so the room's triggers, still don't run under
    // it). Their phases end in their leave, with no closing frames of their own. One over an event keeps the event's pause.
    inline Kind KindOf(int phase, int below, bool subMenuOpen, bool pauseMenuOpen = false)
    {
        bool overMain = below == kPhaseMain;
        if (pauseMenuOpen)
            return phase == kPhaseMain || ((phase == kPhaseSubScreen || phase == kPhaseMap || phase == kPhaseMessage || phase == kPhaseSave) && overMain)
                       ? Kind::Pause
                       : Kind::None;
        if (!overMain)
            return Kind::None;
        if (phase == kPhaseMessage)
            return Kind::Message;
        if (phase == kPhaseSave)
            return Kind::Save;
        if (!subMenuOpen)
            return Kind::None;
        if (phase == kPhaseSubScreen)
            return Kind::SubScreen;
        if (phase == kPhaseMap)
            return Kind::Map;
        return Kind::None;
    }

    // Whether the other player plays in this player's room: connected (its states are coming in),
    // both rooms known and equal, and the other player isn't spectating (then nobody but this player
    // plays here). A spectating local player watches the other one, so it is in the other's room.
    inline bool OtherPlayerHere(bool alive, int localRoom, int otherRoom, bool otherSpectating)
    {
        return alive && localRoom >= 0 && otherRoom >= 0 && localRoom == otherRoom && !otherSpectating;
    }

    enum class Interrupt : uint8_t
    {
        None,
        Death,    // the menu player's life reached 0 (or its think is dying)
        Grab,     // an enemy grabbed the menu player
        GameOver, // the other player died: the game over starts from the menu (which runs)
        Spectating, // this player spectates: the menu is the other player's character's (its bag, its map)
    };

    inline const char* InterruptName(Interrupt i)
    {
        switch (i)
        {
        case Interrupt::None: return "none";
        case Interrupt::Death: return "death";
        case Interrupt::Grab: return "grab";
        case Interrupt::GameOver: return "game over";
        case Interrupt::Spectating: return "spectating";
        }
        return "?";
    }

    // Player think states (cPlayerThinkBase +0x08 state, +0x0C sub): 2 damage (sub = the damage
    // type, the first word of the hit table entry, pl_damage.inl table 0xD8D6F8), 3 dying. Type 6 is
    // the zombie's bite (group 0 index 0; seen in game as think 2/6 during a grab). The types the guard
    // check skips (4 and 0x10..0x13, uPlayerBase::damage 0x512570) are holds too.
    constexpr int kThinkDamage = 2, kThinkDying = 3;
    inline bool IsGrabbed(int thinkState, int thinkSub)
    {
        return thinkState == kThinkDamage && (thinkSub == 6 || thinkSub == 4 || (thinkSub >= 0x10 && thinkSub <= 0x13));
    }

    // A spectator's controlled unit is the other player's character: its inventory showed that player's
    // bag (equip, use, drop), and neither menu could be closed, a spectator's Esc being held back.
    inline Interrupt InterruptOf(int hp, int thinkState, int thinkSub, bool gameOverPending, bool spectating = false)
    {
        if (spectating)
            return Interrupt::Spectating;
        if (hp <= 0 || thinkState == kThinkDying)
            return Interrupt::Death;
        if (IsGrabbed(thinkState, thinkSub))
            return Interrupt::Grab;
        if (gameOverPending)
            return Interrupt::GameOver;
        return Interrupt::None;
    }

    // Pause or not, for a frame in a menu. A death or a grab pauses the menu while it closes. The other
    // player's death runs it: the game over starts from the menu, as a death of the menu player's own
    // character does in single-player (the open inventory goes to the dead phase). Paused and closing,
    // the inventory waited in its closing state on a message that never came, and the game over waited
    // for a playable frame: both games stayed in the inventory.
    inline bool ShouldPause(Policy p, bool otherHere, Interrupt latched)
    {
        if (latched == Interrupt::GameOver)
            return false;
        if (latched != Interrupt::None && latched != Interrupt::Spectating)
            return true;
        switch (p)
        {
        case Policy::Always: return true;
        case Policy::Never: return false;
        case Policy::Coop: return !otherHere;
        }
        return true;
    }

    // What one late frame sees.
    struct Frame
    {
        Kind menu = Kind::None;
        bool otherHere = false;
        int hp = 1;
        int thinkState = 0, thinkSub = 0;
        bool gameOverPending = false;
        bool spectating = false; // this player spectates (StorySpectating)
    };

    // What the glue does this frame.
    struct Step
    {
        bool setPause = false; // write pause modes 7 and 8 = pause (only in a menu)
        bool pause = false;
        bool live = false;     // a running menu: take in and apply messages as on a playable frame
        bool blockPad = false; // the menu player's character reads no input (in a menu, paused or running)
        bool pressEsc = false; // close the menu (an interrupt; again every kCloseRetryMs)
        bool startGameOver = false; // the other player died: start the game over now (from the menu)
        // For the log: what changed this frame.
        bool opened = false, closed = false, pauseChanged = false, interrupted = false;
    };

    class MenuPause
    {
    public:
        // The inventory ignores an Esc while it is still in its main mode (sub-menu mode 6) for a moment;
        // the exit then fades out for ~1 s (modes 7 -> 0xB -> 0xC -> 0xD). Seen in game: 2-4 presses.
        static constexpr uint32_t kCloseRetryMs = 300;
        // The other player's game over takes an inventory or map down itself (the dead phase): the Esc is a
        // fallback only, should the menu still be open after this long. The pause menu is closed at once: while
        // it is open the room control sees a paused game (isGamePause) and doesn't change its phase, and its
        // Esc closes it on the frame.
        static constexpr uint32_t kGameOverCloseMs = 3000;

        explicit MenuPause(Policy policy = Policy::Coop) : m_policy(policy) {}

        void SetPolicy(Policy p) { m_policy = p; }
        Policy GetPolicy() const { return m_policy; }

        Step Update(const Frame& f, uint32_t now)
        {
            Step s;
            if (f.menu == Kind::None)
            {
                s.closed = m_menu != Kind::None;
                m_menu = Kind::None;
                m_latched = Interrupt::None;
                m_closeMs = 0;
                m_closePresses = 0;
                return s;
            }
            s.opened = m_menu == Kind::None;
            m_menu = f.menu;
            if (s.opened)
                m_paused = true; // the phase's enter paused it
            // Interrupts count only while the menu runs: a paused menu's player can't be hit, and the
            // other player's game over is the one reason to close a paused menu too.
            if (m_latched == Interrupt::None)
            {
                // A spectator's pause menu stays: it holds no character's bag or map, and its Esc and the pad's Start
                // reach it like a player's (spectate.h). Closing it at once left a spectator no way to Quit Game.
                bool spectatorMenu = f.spectating && f.menu != Kind::Pause;
                Interrupt i = InterruptOf(f.hp, f.thinkState, f.thinkSub, f.gameOverPending, spectatorMenu);
                if (i == Interrupt::GameOver || i == Interrupt::Spectating || (i != Interrupt::None && !m_paused))
                {
                    m_latched = i;
                    m_latchMs = now;
                    s.interrupted = true;
                    s.startGameOver = i == Interrupt::GameOver;
                }
            }
            bool pause = ShouldPause(m_policy, f.otherHere, m_latched);
            s.setPause = true;
            s.pause = pause;
            s.pauseChanged = s.opened ? !pause : pause != m_paused;
            m_paused = pause;
            s.live = !pause;
            s.blockPad = true;
            bool closeNow = m_latched != Interrupt::GameOver || m_menu == Kind::Pause || now - m_latchMs >= kGameOverCloseMs;
            if (m_latched != Interrupt::None && closeNow && (m_closeMs == 0 || now - m_closeMs >= kCloseRetryMs))
            {
                m_closeMs = now == 0 ? 1 : now;
                m_closePresses++;
                s.pressEsc = true;
            }
            return s;
        }

        Kind Menu() const { return m_menu; }
        bool Paused() const { return m_menu != Kind::None && m_paused; }
        bool Live() const { return m_menu != Kind::None && !m_paused; }
        Interrupt Latched() const { return m_latched; }
        uint32_t ClosePresses() const { return m_closePresses; }

    private:
        Policy m_policy;
        Kind m_menu = Kind::None;
        bool m_paused = false;
        Interrupt m_latched = Interrupt::None;
        uint32_t m_latchMs = 0;
        uint32_t m_closeMs = 0;
        uint32_t m_closePresses = 0;
    };
}
