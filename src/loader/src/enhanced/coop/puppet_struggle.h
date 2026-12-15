#pragma once

// Co-op: a grabbing enemy's "does the target struggle?" for the other player's puppet comes from that
// player's real presses (no game code here; coop_game_test).
//
// Every enemy that grabs or pins asks uEnemyBase::enemyLeverCheck each frame and, when it says yes, runs
// its hold timer down by getLeverCheckConutBias × its own factor instead of by the frame's delta. The controlled
// player struggles when a struggle button is pressed; every other player, the AI partner, rolls a struggle
// by its HP (one frame in 4 above 100 HP). On the room owner's PC the other player's puppet is such a
// player, so a dog let it go after ~1.8 s whether that player pressed anything or not, and a pin could
// never kill it (wiki Co-op, "Enemy sweep, night 2").
//
// The held player's PC counts the frames its player struggles in a damage state (PlayerState
// `struggles`, counting up). The owner's Relay turns each new count into pending presses; an enemy that
// asks about the puppet takes one per call (at most one a frame, as the game's own check), so the
// puppet struggles as often as the real player did, a round trip late. Presses that wait longer than
// kFreshMs, or that the remote state shows out of the damage state, are dropped: they belong to a hold
// that is over.

#include <algorithm>
#include <cstdint>

namespace enhanced::coop::struggle
{
    constexpr uint32_t kFreshMs = 400;  // a press not taken this long after it arrived is dropped
    constexpr uint32_t kMaxPending = 16; // presses waiting at most (a lost stretch, a reconnect)

    class Relay
    {
    public:
        void Reset()
        {
            m_have = false;
            m_pending = 0;
        }

        // Each newer remote state: its press counter, and whether it shows a damage state (think 2/3).
        void OnRemote(uint16_t counter, bool damage, uint32_t nowMs)
        {
            if (!m_have)
            {
                m_have = true;
                m_last = counter;
                return;
            }
            uint32_t added = static_cast<uint16_t>(counter - m_last);
            m_last = counter;
            if (!damage)
            {
                m_pending = 0;
                return;
            }
            if (added == 0)
                return;
            m_received += added;
            m_pending = std::min(m_pending + added, kMaxPending);
            m_arrivedMs = nowMs;
        }

        // An enemy asks whether the puppet struggles this frame: one waiting press, if any.
        bool Take(uint32_t nowMs)
        {
            if (m_pending == 0)
                return false;
            if (nowMs - m_arrivedMs > kFreshMs)
            {
                m_pending = 0;
                return false;
            }
            m_pending--;
            m_taken++;
            return true;
        }

        uint32_t Pending() const { return m_pending; }
        uint32_t Received() const { return m_received; }
        uint32_t Taken() const { return m_taken; }

    private:
        bool m_have = false;
        uint16_t m_last = 0;
        uint32_t m_pending = 0;
        uint32_t m_arrivedMs = 0;
        uint32_t m_received = 0;
        uint32_t m_taken = 0;
    };

    // The weight of one of the puppet's struggles, as uEnemyBase::getLeverCheckConutBias gives the controlled player:
    // `padWeight` while the remote player plays on a gamepad, else 1. A Cerberus pin counts the controlled
    // player's struggles half (× 2, not × 4) while it is in Danger (condition 2); asked from that pin's
    // other-target path, the weight is halved for a puppet in Danger, so the product matches.
    inline float PuppetWeight(bool padInput, float padWeight, bool cerberusPin, uint8_t condition)
    {
        float w = padInput ? padWeight : 1.0f;
        return cerberusPin && condition == 2 ? w * 0.5f : w;
    }
}
