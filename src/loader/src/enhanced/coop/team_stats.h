// Open items day (16 Dec 2026): the results screen shows the team's counts on both PCs.
//
// The results (room phase 17, uGUIResult::initResultRank 0x5CFBA0) read sGameInfo's GameState: the saves (+0x00,
// at most 99 shown), the play time (+0x04, which also gives the rank), the kills (+0x12, at most 999), the shots
// (+0x14, at most 9999) and the recoveries (+0x16, at most 999). Each PC counted its own player only: a kill counts
// on the PC of the player who made it (sEnemy::notifyEnemyDead 0x417BF0 tests the main player), a shot on the PC of
// the player who fired (cPlayerThink::notifyAttack 0x4FA790), a recovery on the PC of the player who used the item
// (sAchievementUnlocker::onUseItem 0x4041E0); the saves on the PC that saved (cRoomPhaseSave::enter 0x60B8C0), and
// each PC's own clock. M11 saw 209 shots on one PC and 206 on the other.
//
// Now each PC sends what its own player adds to the kills, shots and recoveries (TeamStats Add), and adds the other
// player's to its own counts: both hold the team's numbers all the time, in the host's saves and records too (so a
// join or a resync carries them, and nothing is counted twice: the guest's counts start from the host's record). The
// saves and the time stay each PC's own while playing; when the host's room reaches the staff roll or the results, it
// sends its saves and time (HostTotals), and the guest's results show those: one rank on both PCs. Nothing in the
// campaign's results is per character, so nothing is kept per character.
//
// Pure logic, no game access; driven by sync_glue.cpp. Tests: coop_sync_test.

#pragma once

#include "sync_format.h"

#include <algorithm>
#include <cstdint>

namespace enhanced::coop::sync
{
    enum class Stat : uint8_t
    {
        Kill,
        Shot,
        Recovery,
    };

    // The game's caps (0x417CE8, 0x4FA7DE, 0x4042A7).
    inline constexpr uint16_t kMaxKills = 999, kMaxShots = 9999, kMaxRecoveries = 999;

    struct StatCounts
    {
        uint16_t kills = 0, shots = 0, recoveries = 0;
        bool operator==(const StatCounts&) const = default;
    };

    // The other player's Add on top of this PC's counts, with the game's caps.
    inline StatCounts AddRemote(StatCounts c, const TeamStats& m)
    {
        if (m.kind != TeamStatsKind::Add)
            return c;
        c.kills = static_cast<uint16_t>(std::min<uint32_t>(kMaxKills, static_cast<uint32_t>(c.kills) + m.kills));
        c.shots = static_cast<uint16_t>(std::min<uint32_t>(kMaxShots, static_cast<uint32_t>(c.shots) + m.shots));
        c.recoveries = static_cast<uint16_t>(std::min<uint32_t>(kMaxRecoveries, static_cast<uint32_t>(c.recoveries) + m.recoveries));
        return c;
    }

    // Room phases of the ending: the staff roll (16) and the results (17).
    inline constexpr int kPhaseStaffRoll = 16, kPhaseResults = 17;

    // Host: its saves and time go to the guest when its room enters the staff roll or the results (the clock no longer
    // runs there; the second is a fallback should the first have been missed).
    inline bool HostTotalsDue(int lastPhase, int phase)
    {
        return phase != lastPhase && (phase == kPhaseStaffRoll || phase == kPhaseResults);
    }

    class TeamStatsSync
    {
    public:
        // This player's own play added one (the game's own increment; a puppet's shot is never counted here).
        void OnLocal(Stat s)
        {
            uint32_t& n = s == Stat::Kill ? m_kills : s == Stat::Shot ? m_shots : m_recoveries;
            if (n < 0xFFFF)
                n++;
        }
        bool Pending() const { return m_kills != 0 || m_shots != 0 || m_recoveries != 0; }

        // Every late frame while the session runs: one Add with what is pending (more than 255 of one: the rest in the
        // next one). Returns whether one was posted.
        bool Flush(Outbox& out)
        {
            if (!Pending())
                return false;
            TeamStats m;
            m.kind = TeamStatsKind::Add;
            m.kills = Take(m_kills);
            m.shots = Take(m_shots);
            m.recoveries = Take(m_recoveries);
            Post(out, SyncMessage::TeamStats, m);
            return true;
        }

        // The session ended: nothing pending is carried into the next one (its counts start from the host's record).
        void Reset() { m_kills = m_shots = m_recoveries = 0; }

        static TeamStats HostTotals(uint32_t saves, uint32_t playTimeBits)
        {
            TeamStats m;
            m.kind = TeamStatsKind::HostTotals;
            m.saves = saves;
            m.playTimeBits = playTimeBits;
            return m;
        }

    private:
        static uint8_t Take(uint32_t& n)
        {
            uint8_t v = static_cast<uint8_t>(std::min<uint32_t>(n, 0xFF));
            n -= v;
            return v;
        }

        uint32_t m_kills = 0, m_shots = 0, m_recoveries = 0;
    };
}
