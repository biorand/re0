#pragma once

// Co-op: when the other player's shots are replayed on the unit that shows that player here (its puppet, or the
// spectated unit while this player spectates). Pure C++ (tested in coop_enemy_test.cpp); the glue is in
// enemy_glue.cpp (PlayShots, UpdateShotReplay). The wiki's Co-op page, "Test session fixes (16 Dec 2026)", Combat
// effects.
//
// A replay is the game's own weapon state machine: changeState(1, 5 | 6, 0) on the unit's think, whose fire step
// spawns the muzzle flash, the shot's sound, the casing or the projectile (the hits are dropped). Two things the game
// does on the shooter's PC don't happen by themselves on a replayed unit, whose think never runs the controls (fn0):
//   * the end of the shot: back to the aim pose (1, 0, 2), or to state 0. The automatic weapons (think +0x6C =
//     0x5050C0) fire every 6 frames for as long as the state stays (1, 5), so a puppet's sub-machine gun would never
//     stop. A replay ends when the shooter's latest think state (PlayerState) has left fire and reload, and the
//     replay has run kMinFrames (the shot's event can come before the state that shows it);
//   * the pace: shots that arrive together (after a pause or a stall: seven in one frame in the 15 Dec session) were
//     all started in one frame, so each restart cut the one before and only one showed. Now one starts at a time,
//     kGapFrames apart at least, and at most kMaxQueued wait (the older ones are dropped: they are late anyway).

#include "combat_format.h"

#include <cstdint>
#include <deque>

namespace enhanced::coop::combat
{
    class ShotReplay
    {
    public:
        static constexpr uint32_t kMinFrames = 15; // a replay runs at least this long (250 ms at 60 fps)
        static constexpr uint32_t kGapFrames = 6;  // between two replay starts (an automatic weapon's own pace)
        static constexpr size_t kMaxQueued = 2;

        enum class Action
        {
            None,
            Start, // changeState(1, 5 | 6, 0) with `shot` (its kind, aim direction and weapon)
            End,   // the replay is over: the unit's think back to (1, 0, 2) if the shooter aims, else 0
        };

        // `count` new events of `shot` (ShotCounter::Accept).
        void Push(const ShotFired& shot, int count)
        {
            for (int i = 0; i < count; i++)
            {
                m_queue.push_back(shot);
                if (m_queue.size() > kMaxQueued)
                {
                    m_queue.pop_front();
                    m_dropped++;
                }
            }
        }

        // Once a playable frame. `remoteState` / `remoteSub`: the shooter's latest think state.
        Action Update(uint32_t frame, uint8_t remoteState, uint8_t remoteSub, ShotFired& out)
        {
            if (!m_queue.empty() && (!m_active || frame - m_start >= kGapFrames))
            {
                out = m_queue.front();
                m_queue.pop_front();
                m_active = true;
                m_start = frame;
                m_started++;
                return Action::Start;
            }
            bool remoteFiring = remoteState == 1 && (remoteSub == 5 || remoteSub == 6);
            if (m_active && frame - m_start >= kMinFrames && !remoteFiring)
            {
                m_active = false;
                return Action::End;
            }
            return Action::None;
        }

        // The unit is gone (left the room, parked, the session ended): nothing to end on it.
        void Clear()
        {
            m_queue.clear();
            m_active = false;
        }

        bool Active() const { return m_active; }
        size_t Queued() const { return m_queue.size(); }
        uint32_t Started() const { return m_started; }
        uint32_t Dropped() const { return m_dropped; }

    private:
        std::deque<ShotFired> m_queue;
        bool m_active = false;
        uint32_t m_start = 0;
        uint32_t m_started = 0;
        uint32_t m_dropped = 0;
    };
}
