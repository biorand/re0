#pragma once

// Co-op: the other player's puppet fades out when that player leaves this room through a door and fades in
// when that player comes in, instead of popping (16 Dec 2026). No game code here; coop_game_test.
//
// The alpha is MT's uBaseModel alpha at unit +0x158 (uCharaBase::mTransparency): 1 opaque, 0 not drawn, the
// transparent draw path in between; the enemies fade with it too (uEnemyBase::enemySetModelTransparency). The
// puppet's weapon is a unit of its own (uWeapon, parent +0x30) and gets the same alpha.
//  * Out: from the first state that says the remote player's door leads out of this room (PlayerState
//    kStateDoor, doorRoom != listRoom). The door's own fade-out on that PC takes 0.5 s too, then the room
//    changes there and the puppet is parked (hidden) here.
//  * In: when the puppet is shown because the remote player came into the room this player was already in
//    (not when this player is the one who came in: its own screen fades in then).

#include <cstdint>

namespace enhanced::coop
{
    class PuppetFade
    {
    public:
        static constexpr uint32_t kFadeMs = 500;

        // The puppet was hidden or shown at once: opaque, no fade running.
        void Reset()
        {
            m_outFromMs = 0;
            m_inFromMs = 0;
            m_out = false;
            m_in = false;
        }

        // The puppet was shown because the remote player came in: fade in from 0.
        void StartIn(uint32_t nowMs)
        {
            m_in = true;
            m_inFromMs = nowMs;
        }

        // A frame of a shown puppet; leaving: the remote player's door leads out of this room. The alpha to use.
        float Update(bool leaving, uint32_t nowMs)
        {
            if (leaving)
            {
                if (!m_out)
                {
                    m_out = true;
                    m_outFromMs = nowMs;
                }
                m_in = false;
                return Ramp(nowMs - m_outFromMs, true);
            }
            m_out = false;
            if (!m_in)
                return 1.0f;
            float a = Ramp(nowMs - m_inFromMs, false);
            if (a >= 1.0f)
                m_in = false;
            return a;
        }

        bool Fading() const { return m_out || m_in; }

    private:
        static float Ramp(uint32_t elapsedMs, bool out)
        {
            float t = elapsedMs >= kFadeMs ? 1.0f : static_cast<float>(elapsedMs) / static_cast<float>(kFadeMs);
            return out ? 1.0f - t : t;
        }

        uint32_t m_outFromMs = 0;
        uint32_t m_inFromMs = 0;
        bool m_out = false;
        bool m_in = false;
    };
}
