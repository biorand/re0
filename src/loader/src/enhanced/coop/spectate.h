#pragma once

// A player who doesn't control a character (pure, tested by coop_game_test): the spectator's world freezes
// with the other player's, and the switch-character button watches the other player.
//
// * Freeze: while this PC spectates (the guest before Billy joins, the waiting player of a split) its controlled
//   unit is the other player's character, placed from that player's states, and its enemies are that player's
//   puppets. When the other PC stops moving its characters (an inventory, map, message, door, pause or event
//   pause turns move line 9 off there; the PlayerState flag kStateFrozen says so) or its states stop coming (a
//   load), the units here still animated their last motion in place: Rebecca walked on the spot. FreezeWanted
//   says when this PC stops its own character line too; the glue holds line 9 (sGameUnit).
// * Watch: the switch-character button (single-player's zap; nothing in co-op) shows the other player's
//   character with its camera, without taking it over. Our own character gets no input meanwhile. Only with
//   both players in one room: the camera then follows the partner the way the game's own camera target 1 does
//   (cRoomPhaseMain::move picks the cut from the partner's position). Apart, the other room isn't loaded here.

#include <cstdint>

namespace enhanced::coop::spectate
{
    // ---- Freeze ---------------------------------------------------------------------------------------

    // No state for this long: the other PC's game loop stopped (a load, a hang), so its characters did.
    inline constexpr uint32_t kStaleMs = 400;

    struct FreezeFrame
    {
        bool spectating = false;     // this PC's controlled unit is the other player's character
        bool connected = false;      // the other player's states are coming in (NetAlive)
        bool mainPhase = false;      // this PC is in the room's main phase (its own events and loads run as they are)
        bool remoteFrozen = false;   // the other player's state (at the playback time) has kStateFrozen
        bool remoteElsewhere = false; // the other player is in another room: this PC follows it there next
        uint32_t sinceStateMs = 0;   // since the last state arrived
    };

    enum class FreezeWhy : uint8_t
    {
        None,
        Frozen,    // the other PC stopped its characters
        Stale,     // no states
        Elsewhere, // the other player went through a door: until this PC follows it
    };

    inline FreezeWhy FreezeWanted(const FreezeFrame& f)
    {
        if (!f.spectating || !f.connected || !f.mainPhase)
            return FreezeWhy::None;
        if (f.remoteFrozen)
            return FreezeWhy::Frozen;
        if (f.sinceStateMs >= kStaleMs)
            return FreezeWhy::Stale;
        if (f.remoteElsewhere)
            return FreezeWhy::Elsewhere;
        return FreezeWhy::None;
    }

    inline const char* FreezeWhyText(FreezeWhy w)
    {
        switch (w)
        {
        case FreezeWhy::Frozen: return "the other player's characters stopped there (a menu, a message, a door or a pause)";
        case FreezeWhy::Stale: return "no state from the other player (its game is loading)";
        case FreezeWhy::Elsewhere: return "the other player went into another room (until this PC follows)";
        case FreezeWhy::None: break;
        }
        return "-";
    }

    // ---- Watch ----------------------------------------------------------------------------------------

    // The camera target (sGameInfo +0x58): 0 the controlled character, 1 the partner, 2 a script's camera.
    inline constexpr int kCameraControlled = 0;
    inline constexpr int kCameraPartner = 1;

    struct WatchFrame
    {
        bool pressed = false;        // the switch-character button, this frame (the real pad, playable frames)
        bool session = false;        // a co-op session with the network puppet
        bool spectating = false;     // this PC spectates (it controls no character of its own)
        bool mainPhase = false;      // the room's main phase (no event, door or load)
        bool otherConnected = false; // the other player's states are coming in
        bool otherSpectating = false; // the other player controls no character
        bool otherHere = false;      // the other player's character is in our room and shown (not parked)
        bool ownHurt = false;        // our character is hit, grabbed or dying (think state 2 or 3, or HP 0)
        int cameraTarget = 0;        // sGameInfo +0x58 now
    };

    enum class Refusal : uint8_t
    {
        None,
        Apart,         // the other player is in another room
        NotPlaying,    // the other player controls no character (it spectates)
        NoOne,         // no other player
        Busy,          // a script's camera, or our character is hurt
    };

    enum class StopWhy : uint8_t
    {
        None,
        Pressed,
        Left,          // the other player left the room, spectates or dropped
        Hurt,          // our character was hit or grabbed
        Camera,        // a script changed the camera target
        Phase,         // an event, a door or a load
        Session,       // no session, or this PC spectates now
    };

    struct WatchStep
    {
        bool start = false;          // set the camera target to the partner, our input off
        bool stop = false;           // back to our character (restoreCamera: the target is still ours to put back)
        bool restoreCamera = false;
        Refusal refused = Refusal::None;
        StopWhy why = StopWhy::None;
    };

    class Watch
    {
    public:
        bool On() const { return m_on; }

        WatchStep Update(const WatchFrame& f)
        {
            WatchStep s;
            if (!m_on)
            {
                if (!f.pressed || !f.session || f.spectating || !f.mainPhase)
                    return s;
                if (!f.otherConnected)
                    s.refused = Refusal::NoOne;
                else if (f.otherSpectating)
                    s.refused = Refusal::NotPlaying;
                else if (!f.otherHere)
                    s.refused = Refusal::Apart;
                else if (f.ownHurt || f.cameraTarget != kCameraControlled)
                    s.refused = Refusal::Busy;
                else
                {
                    s.start = true;
                    m_on = true;
                }
                return s;
            }
            if (!f.session || f.spectating)
                s.why = StopWhy::Session;
            else if (f.cameraTarget != kCameraPartner)
                s.why = StopWhy::Camera;
            else if (!f.mainPhase)
                s.why = StopWhy::Phase;
            else if (!f.otherConnected || f.otherSpectating || !f.otherHere)
                s.why = StopWhy::Left;
            else if (f.ownHurt)
                s.why = StopWhy::Hurt;
            else if (f.pressed)
                s.why = StopWhy::Pressed;
            if (s.why == StopWhy::None)
                return s;
            s.stop = true;
            s.restoreCamera = f.cameraTarget == kCameraPartner;
            m_on = false;
            return s;
        }

        // Forget it without a step (the glue put things back itself: a session that ended).
        void Reset() { m_on = false; }

    private:
        bool m_on = false;
    };

    inline const char* StopWhyText(StopWhy w)
    {
        switch (w)
        {
        case StopWhy::Pressed: return "the button again";
        case StopWhy::Left: return "the other player left the room";
        case StopWhy::Hurt: return "our character was hit";
        case StopWhy::Camera: return "a script took the camera";
        case StopWhy::Phase: return "an event, a door or a load";
        case StopWhy::Session: return "the session or the roles changed";
        case StopWhy::None: break;
        }
        return "-";
    }

    inline const char* RefusalText(Refusal r)
    {
        switch (r)
        {
        case Refusal::Apart: return "the other player is in another room";
        case Refusal::NotPlaying: return "the other player has no character in play";
        case Refusal::NoOne: return "no other player";
        case Refusal::Busy: return "not now (a script's camera, or our character is hurt)";
        case Refusal::None: break;
        }
        return "-";
    }
}
