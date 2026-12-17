#pragma once

// A player who doesn't control a character (pure, tested by coop_game_test): the spectator's world freezes
// with the other player's, and a player can spectate the other one wherever it is.
//
// * Freeze: while this PC spectates (the guest before Billy joins, the waiting player of a split, a player away) its
//   controlled unit is the other player's character, placed from that player's states, and its enemies are that
//   player's puppets. When the other PC stops moving its characters (an inventory, map, message, door, pause or event
//   pause turns move line 9 off there; the PlayerState flag kStateFrozen says so) or its states stop coming (a
//   load), the units here still animated their last motion in place: Rebecca walked on the spot. FreezeWanted
//   says when this PC stops its own character line too; the glue holds line 9 (sGameUnit).
// * Away (17 Dec 2026, the session feedback's "spectating doesn't work in another room and doesn't follow"): the
//   switch-character button's short press (single-player's zap; nothing in co-op), or a caller (coop.h SpectateStart:
//   a wait for the other player to come, the story's waits), shows the other player's character wherever it is,
//   without taking it over and without moving our own character:
//   - Camera: both in one room. The camera follows the partner the way the game's own camera target 1 does
//     (cRoomPhaseMain::move picks the cut from the partner's position); our character stays where it is, with no input.
//   - Follow: apart (or the other player leaves the room). Our character's place is kept, and this PC spectates the
//     way a split's spectator does: the other player's character is the controlled unit, our own is parked, and the PC
//     goes through the other player's doors with it, any number of them.
//   - Return: the spectate ends while this PC shows another room: back into our character's room (a warp), still
//     spectating until it is there; then our character is back at its place and in control.
//   When the other player comes into the room our character was left in, the follow ends there (our character back at
//   its place) and the camera watch goes on.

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

    // ---- Away ---------------------------------------------------------------------------------------

    // The camera target (sGameInfo +0x58): 0 the controlled character, 1 the partner, 2 a script's camera.
    inline constexpr int kCameraControlled = 0;
    inline constexpr int kCameraPartner = 1;
    // The glue changes the target under the veil (veil.h), a few frames after the step: until then the Camera mode
    // sees our own target, so only another one (a script's, 2) ends it as taken (17 Dec 2026).
    inline constexpr bool CameraTaken(int target) { return target != kCameraControlled && target != kCameraPartner; }

    enum class AwayMode : uint8_t
    {
        Off,
        Camera, // one room: the camera on the partner, our character still, no input
        Follow, // apart: this PC spectates and follows the other player's rooms; our character's place kept
        Return, // ending apart: back into our character's room, still spectating until there
    };

    struct AwayFrame
    {
        bool pressed = false;         // the switch-character button's short press, this frame: toggles the watch
        bool called = false;          // a caller wants this player to spectate (SpectateStart)
        bool session = false;         // a co-op session with the network puppet
        bool storySpectating = false; // the story's split already has this player out of play
        bool mainPhase = false;       // this PC's room's main phase (no event, door or load)
        bool otherConnected = false;  // the other player's states are coming in
        bool otherSpectating = false; // the other player controls no character (the story's, or away itself)
        bool otherHere = false;       // Off / Camera: the other player's character is in this PC's room and shown (not parked)
        bool inOwnRoom = false;       // Follow / Return: this PC shows the room our character was left in
        bool otherInOwnRoom = false;  // Follow / Return: the other player is in the room our character was left in
        bool ownHurt = false;         // Off / Camera: our character is hit, grabbed or dying (think state 2 or 3, or HP 0)
        int cameraTarget = 0;         // sGameInfo +0x58 now
        bool settling = false;        // the last change isn't done yet (the veil, our character's way back, the away flag)
        bool stayHere = false;        // a caller's spectate that watches only in this room (no follow: the reunite wait)
    };

    enum class Refusal : uint8_t
    {
        None,
        NotPlaying,    // the other player controls no character (it spectates)
        NoOne,         // no other player
        Busy,          // a script's camera, or our character is hurt
    };

    enum class StopWhy : uint8_t
    {
        None,
        Pressed,       // the button again
        Called,        // the caller ended its spectate
        Left,          // the other player spectates, or dropped
        Hurt,          // our character was hit or grabbed
        Camera,        // a script changed the camera target
        Phase,         // an event, a door or a load (Camera)
        Session,       // no session, or the story has this player spectate now
    };

    struct AwayStep
    {
        bool cameraOn = false;    // the camera target to the partner, our input off (Camera starts)
        bool cameraOff = false;   // the camera target back to ours (Camera ends while the target is still the partner's)
        bool followStart = false; // keep our character's place; this PC spectates and follows the other player
        bool followEnd = false;   // this PC shows our character's room: our character back at its place, in control
        bool returnStart = false; // stop following: a warp back into our character's room, spectating until there
        Refusal refused = Refusal::None; // a press that does nothing (the glue says why)
        StopWhy why = StopWhy::None;     // why Camera, Follow or the watch ended
    };

    class Away
    {
    public:
        AwayMode Mode() const { return m_mode; }
        bool Watching() const { return m_watch; } // the button's watch is on
        // This PC spectates for it (the glue's StorySpectating side): following, or on the way back.
        bool Spectating() const { return m_mode == AwayMode::Follow || m_mode == AwayMode::Return; }
        bool Following() const { return m_mode == AwayMode::Follow; }

        AwayStep Update(const AwayFrame& f)
        {
            AwayStep s;
            // The button toggles the watch; during a caller's spectate it does nothing (that one isn't the player's to end).
            if (f.pressed && f.session && !f.storySpectating && !f.called)
            {
                if (m_watch)
                {
                    m_watch = false;
                    s.why = StopWhy::Pressed;
                }
                else if (f.mainPhase && m_mode == AwayMode::Off)
                {
                    if (!f.otherConnected)
                        s.refused = Refusal::NoOne;
                    else if (f.otherSpectating)
                        s.refused = Refusal::NotPlaying;
                    else if (f.ownHurt || f.cameraTarget != kCameraControlled)
                        s.refused = Refusal::Busy;
                    else
                        m_watch = true;
                }
            }
            bool lost = !f.session || f.storySpectating || !f.otherConnected || f.otherSpectating;
            if (m_watch && lost)
            {
                m_watch = false;
                s.why = !f.session || f.storySpectating ? StopWhy::Session : StopWhy::Left;
            }
            bool wanted = m_watch || f.called;
            if (!wanted && s.why == StopWhy::None && m_mode != AwayMode::Off)
                s.why = m_calledBefore ? StopWhy::Called : StopWhy::Pressed;
            m_calledBefore = f.called;
            switch (m_mode)
            {
            case AwayMode::Off:
                // A caller's spectate waits for a moment it can start; any start waits until the last change is done (a
                // follow's end runs under the veil a few frames later: until then this PC still shows the other player's
                // character, and "the other player is here" reads false: a new follow started every frame, 17 Dec 2026).
                if (!wanted || lost || !f.mainPhase || f.ownHurt || f.cameraTarget != kCameraControlled || f.settling)
                    break;
                if (!f.otherHere && f.stayHere)
                    break; // watched only here: waits until the other player is in this room
                if (f.otherHere)
                {
                    m_mode = AwayMode::Camera;
                    s.cameraOn = true;
                }
                else
                {
                    m_mode = AwayMode::Follow;
                    s.followStart = true;
                }
                break;
            case AwayMode::Camera:
            {
                StopWhy why = !f.session || f.storySpectating ? StopWhy::Session
                              : CameraTaken(f.cameraTarget)         ? StopWhy::Camera
                              : !f.mainPhase                        ? StopWhy::Phase
                              : !f.otherConnected || f.otherSpectating ? StopWhy::Left
                              : f.ownHurt                           ? StopWhy::Hurt
                              : !wanted                             ? s.why
                                                                    : StopWhy::None;
                if (why == StopWhy::None && !f.otherHere && f.stayHere)
                {
                    // Watched only here: the other player left: back to our character until it is here again.
                    s.cameraOff = true;
                    s.why = StopWhy::Left;
                    m_mode = AwayMode::Off;
                    break;
                }
                if (why == StopWhy::None && !f.otherHere)
                {
                    // The other player left the room: follow it.
                    s.cameraOff = true;
                    s.followStart = true;
                    m_mode = AwayMode::Follow;
                    break;
                }
                if (why == StopWhy::None)
                    break;
                s.cameraOff = true; // the glue puts the camera back only while it is still the partner's
                s.why = why;
                m_mode = AwayMode::Off;
                if (why != StopWhy::Pressed && why != StopWhy::Called)
                    m_watch = false; // the button's watch ends with it; a caller's starts again when it can
                break;
            }
            case AwayMode::Follow:
                if (f.inOwnRoom && f.otherInOwnRoom && f.mainPhase)
                {
                    // The other player came into our character's room, and this PC with it: our character back at its
                    // place; the camera watch goes on from the next frame while it is still wanted.
                    s.followEnd = true;
                    m_mode = AwayMode::Off;
                    break;
                }
                if (wanted && !lost)
                    break;
                if (f.inOwnRoom && f.mainPhase)
                {
                    s.followEnd = true;
                    m_mode = AwayMode::Off;
                }
                else
                {
                    s.returnStart = true;
                    m_mode = AwayMode::Return;
                }
                break;
            case AwayMode::Return:
                if (f.inOwnRoom && f.mainPhase)
                {
                    s.followEnd = true;
                    m_mode = AwayMode::Off;
                }
                break;
            }
            return s;
        }

        // Forget it without a step (the glue put things back itself: a session that ended).
        void Reset()
        {
            m_mode = AwayMode::Off;
            m_watch = false;
            m_calledBefore = false;
        }

    private:
        AwayMode m_mode = AwayMode::Off;
        bool m_watch = false;
        bool m_calledBefore = false;
    };

    inline const char* StopWhyText(StopWhy w)
    {
        switch (w)
        {
        case StopWhy::Pressed: return "the button again";
        case StopWhy::Called: return "its caller ended it";
        case StopWhy::Left: return "the other player spectates or dropped";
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
        case Refusal::NotPlaying: return "the other player has no character in play";
        case Refusal::NoOne: return "no other player";
        case Refusal::Busy: return "not now (a script's camera, or our character is hurt)";
        case Refusal::None: break;
        }
        return "-";
    }

    // The label a caller gives (SpectateStart): printable ASCII, at most one "%s" (the other player's name); anything else
    // falls back to "Spectating %s".
    inline bool LabelFormatOk(const char* f)
    {
        if (f == nullptr || *f == '\0')
            return false;
        int names = 0;
        size_t n = 0;
        for (const char* p = f; *p != '\0'; p++, n++)
        {
            unsigned char c = static_cast<unsigned char>(*p);
            if (c < 0x20 || c >= 0x7F || n >= 40)
                return false;
            if (c == '%')
            {
                if (p[1] != 's' || ++names > 1)
                    return false;
                p++;
                n++;
            }
        }
        return true;
    }
}
