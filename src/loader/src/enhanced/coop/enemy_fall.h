#pragma once

// Co-op: an enemy that left the world on the PC that runs its AI (no game code here; coop_enemy_test).
//
// The Dec 2026 enemy sweep saw three enemies fall through the floor on the room owner's PC: two
// Cerberus (tr09 at z -60 and tr02 at z 526, both outside the room's walls, which end at z 85 and
// z 370) and a giant spider in dm00 (Y -34538, 6000 units sideways). None came back in ~30 later runs
// (owner on either PC, hand-offs every few seconds, leaving and coming back, resyncs, owner hitches),
// and the cause wasn't found; the spider's fall came before its surface was synced. A fallen unit
// keeps running its AI under the room where nobody can reach or kill it (the room never clears), and
// its states go to the other PC too.
//
// FallGuard watches the live units this PC runs. Each one's home is where it was first seen in the
// room (its spawn, or the state a take-over wrote). Its ground is the lowest height where it stood
// still (|dY| < kStillY for kStillFrames frames) no deeper than kMaxStep below the ground before, so
// a spider that drops from the ceiling to the floor lowers it, a fall into nothing never does. A unit
// more than kFallDepth below its ground has left the world: Check says Restore once, and the glue
// puts it back at its home (logged with its last positions), as a fresh unit there would stand.

#include <cmath>
#include <cstdint>
#include <map>

namespace enhanced::coop::enemy
{
    struct FallGuard
    {
        static constexpr float kStillY = 0.5f;      // a frame's height change that counts as standing
        static constexpr int kStillFrames = 5;
        static constexpr float kMaxStep = 600.0f;   // a lower ground is trusted only this far below the last
        static constexpr float kFallDepth = 3000.0f; // this far below its ground: out of the world (rooms are at most ~2200 tall)
        static constexpr uint32_t kHistory = 16;    // last positions kept for the log

        struct Sample
        {
            float pos[3] = {};
            uint8_t routine = 0, sub = 0;
            uint16_t motion = 0;
        };

        struct Track
        {
            float home[3] = {};
            float homeQuat[4] = {0, 0, 0, 1};
            int32_t homeVariant = -1;
            float ground = 0.0f;
            float prevY = 0.0f;
            int still = 0;
            uint32_t restores = 0;
            Sample history[kHistory];
            uint32_t samples = 0;
        };

        enum class Verdict : uint8_t
        {
            Ok,
            Restore, // out of the world: put it back at home
        };

        // A unit seen this frame (alive and run here). quat / variant: kept as its home's.
        Verdict Check(uint32_t key, const float pos[3], const float quat[4], int32_t variant, uint8_t routine, uint8_t sub,
                      uint16_t motion)
        {
            auto it = tracks_.find(key);
            if (it == tracks_.end())
            {
                Track t;
                for (int i = 0; i < 3; i++)
                    t.home[i] = pos[i];
                for (int i = 0; i < 4; i++)
                    t.homeQuat[i] = quat[i];
                t.homeVariant = variant;
                t.ground = pos[1];
                t.prevY = pos[1];
                it = tracks_.emplace(key, t).first;
            }
            Track& t = it->second;
            Sample& s = t.history[t.samples++ % kHistory];
            for (int i = 0; i < 3; i++)
                s.pos[i] = pos[i];
            s.routine = routine;
            s.sub = sub;
            s.motion = motion;
            float y = pos[1];
            t.still = std::fabs(y - t.prevY) < kStillY ? t.still + 1 : 0;
            t.prevY = y;
            if (t.still >= kStillFrames && y < t.ground && y >= t.ground - kMaxStep)
                t.ground = y;
            if (y < t.ground - kFallDepth)
            {
                t.restores++;
                t.prevY = t.home[1];
                t.still = 0;
                return Verdict::Restore;
            }
            return Verdict::Ok;
        }

        const Track* Find(uint32_t key) const
        {
            auto it = tracks_.find(key);
            return it != tracks_.end() ? &it->second : nullptr;
        }

        // The i-th sample back from the newest (0 = newest), or null.
        const Sample* Back(const Track& t, uint32_t i) const
        {
            if (i >= t.samples || i >= kHistory)
                return nullptr;
            return &t.history[(t.samples - 1 - i) % kHistory];
        }

        void Forget(uint32_t key) { tracks_.erase(key); }
        void Clear() { tracks_.clear(); }
        size_t Size() const { return tracks_.size(); }

    private:
        std::map<uint32_t, Track> tracks_;
    };
}
