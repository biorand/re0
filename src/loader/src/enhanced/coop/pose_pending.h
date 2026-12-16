#pragma once

// Co-op: a pose the other player's character takes on its own PC that this PC's copy of it hasn't shown yet
// (16 Dec 2026 session, item 16: sh1d's cage dropped right after Billy's winch). Pure C++; the glue is story_glue.cpp
// (the PlayerEventStart skip in the rest of the other player's run, and EventProc 10).
//
// sh1d T8 (Billy's winch) poses Billy at the winch (PlayerEventStart 4: cPlayerThink motion 0x73, think state 15)
// and then sets flag 185 (the cage is up). Flag 185 starts T17 (RoomAuto), whose EventProc 10
// (sEventScript::pool) answers "nobody holds the winch" unless the main or the sub unit plays motion 0x73
// (getPlayerAnimNo2, the motion id without its bank); then T17 lowers the cage and clears flag 185 (GameOver for a
// player under it). In co-op the rest of T8 also runs on the Rebecca PC (after the directly played Demo 38), where
// Billy is the other player's puppet: PlayerEventStart is skipped there (it would pose this PC's own Rebecca) and
// flag 185 is set at once, while the puppet still plays Billy's motion from before the pose (0x209) until his PC's
// next states arrive (0.6 s in the test). The room owner's T17 ran in that gap and dropped the cage on the Rebecca
// PC; its flag 185 = 0 then fought Billy's 1, and the cage was down for Rebecca while Billy held the winch.
//
// So a PlayerEventStart skipped because it poses the other player's character is noted here: until a state of that
// player shows the pose's motion (or kTimeoutMs passes, or that player leaves the room), this PC counts the
// character as playing it. Once a state has shown it, the other player's live states decide again (Billy letting go
// of the winch drops the cage, as in single-player).

#include <cstdint>

namespace enhanced::coop::story
{
    // cPlayerThink::PlayerEventStart n's motion (0x4F9A20): 1 -> 0x71, 4 -> 0x73, 8 -> 0x78; 0 for the others
    // (they start an AI job, not a pose).
    inline constexpr uint16_t PoseMotion(int32_t n)
    {
        switch (n)
        {
        case 1:
            return 0x71;
        case 4:
            return 0x73;
        case 8:
            return 0x78;
        default:
            return 0;
        }
    }

    class PendingPose
    {
    public:
        static constexpr uint32_t kTimeoutMs = 5000;

        // This PC skipped the op that poses the other player's character (`character`) into `motion` (no bank) in
        // room `room` (a base room).
        void Note(uint8_t character, uint16_t motion, uint16_t room, uint32_t nowMs)
        {
            m_active = motion != 0;
            m_character = character;
            m_motion = static_cast<uint16_t>(motion & 0xFF);
            m_room = room;
            m_sinceMs = nowMs;
        }
        void Clear() { m_active = false; }

        // Whether the other player's character plays `motion` (its motion id without the bank, as getPlayerAnimNo2
        // reads it), as far as this PC can tell: `peerHere` (it is in `room`, this PC's room, not spectating) and its
        // latest state's motion is `remoteMotion` (0xFFFF: no state). A state with the pending motion confirms the
        // pose and ends the note; a timeout or the player leaving ends it too.
        bool Plays(uint16_t motion, bool peerHere, uint16_t room, uint16_t remoteMotion, uint32_t nowMs)
        {
            motion = static_cast<uint16_t>(motion & 0xFF);
            if (!peerHere)
            {
                m_active = false;
                return false;
            }
            if (remoteMotion != 0xFFFF && (remoteMotion & 0xFF) == motion)
            {
                if (m_active && m_motion == motion)
                    m_active = false; // confirmed: its states decide from now on
                return true;
            }
            if (m_active && nowMs - m_sinceMs >= kTimeoutMs)
                m_active = false;
            return m_active && m_motion == motion && m_room == room;
        }

        bool Active() const { return m_active; }
        uint8_t Character() const { return m_character; }
        uint16_t Motion() const { return m_motion; }
        uint32_t SinceMs() const { return m_sinceMs; }

    private:
        bool m_active = false;
        uint8_t m_character = 0;
        uint16_t m_motion = 0;
        uint16_t m_room = 0;
        uint32_t m_sinceMs = 0;
    };
}
