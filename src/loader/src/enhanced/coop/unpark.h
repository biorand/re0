#pragma once

// Co-op: where a spectator's own character comes back when its player plays again, and the camera
// cut a demo's end may set (no game code here; coop_game_test).
//
// While a player spectates (a mid-game split, the guest from the new game until Billy's join), its
// own character is the partner unit, hidden and kept below the floor ("parked"). When the player
// plays again it is put into the watched character's scene and shown ("unparked"), and the next
// frame makes it the controlled unit again.
//
// The crash this guards against (tr0f T6, Billy's join, Demo 26): the guest's Billy was unparked
// 120 units to the side of the watched Rebecca, which in tr0f is outside the train car, in no camera
// zone. At the demo's end cRoomPhaseEventDemo_update (0x6081C0, state 2) switches from the demo's
// scene back to the controlled unit's (0x61D7F0, which resets the scene's cut +0x10 to -1), looks up
// the camera zone at the controlled unit's position (0x53F7A0) and sets that cut (0x618C10 called at
// 0x608596). With no zone there the cut stayed -1 and 0x618C10 asserted (tsl/array.h:50, cut < 20,
// at 0x618C94) on the guest, after a skip or at the demo's natural end alike. The script had already
// put Billy where the host has him: ChPosSet 0x30000 (6.77, 0, -1.81) before Demo 26, on the parked
// unit, which the unpark then overwrote.
//
// The spot, the first of these that lies in one of the scene's camera zones:
//   1. where a script op put the parked unit (it is no longer where the park put it): the same spot
//      as on the other PC, since the scripts are the same;
//   2. next to the watched character (120 units to its side, as before);
//   3. on the watched character (a player stands there, so a camera zone covers it).
// If none is in a zone, 3. A scene without camera data to ask (the check can't tell) takes the first.

#include <cmath>
#include <cstdint>

namespace enhanced::coop::unpark
{
    constexpr float kBesideDistance = 120.0f;
    // A script op moved the parked unit when it is this far from where the park put it. The park
    // rewrites the position every spectating frame, so only what moved it since the last such frame
    // (a script op after the player played again) counts.
    constexpr float kMovedDistance = 100.0f;
    // The camera cuts of a scene (tsl::array<cut, 20> at +0x38, stride 0x140; 0x618C10 asserts).
    constexpr uint32_t kCameraCuts = 20;

    enum class Source : uint8_t
    {
        Script, // 1.
        Beside, // 2.
        OnOther // 3.
    };

    inline const char* SourceName(Source s)
    {
        switch (s)
        {
        case Source::Script: return "where the script put it";
        case Source::Beside: return "beside the watched character";
        default: return "on the watched character";
        }
    }

    struct Spot
    {
        float pos[3];
        float yaw;
        Source source;
    };

    inline bool MovedSincePark(const float own[3], const float park[3])
    {
        float dx = own[0] - park[0], dy = own[1] - park[1], dz = own[2] - park[2];
        return dx * dx + dy * dy + dz * dz > kMovedDistance * kMovedDistance;
    }

    // Tank-control yaw: forward is (sin yaw, cos yaw) in x/z; the side the unpark has always used is
    // (cos yaw, -sin yaw).
    inline void Beside(const float other[3], float otherYaw, float out[3])
    {
        out[0] = other[0] + kBesideDistance * std::cos(otherYaw);
        out[1] = other[1];
        out[2] = other[2] - kBesideDistance * std::sin(otherYaw);
    }

    // inCameraZone(const float pos[3]) -> bool: whether a camera zone of the target scene holds pos.
    template <class InCameraZone>
    Spot Choose(const float own[3], float ownYaw, const float park[3], bool parkKnown, const float other[3], float otherYaw,
                InCameraZone inCameraZone)
    {
        Spot s{};
        if (parkKnown && MovedSincePark(own, park))
        {
            s = {{own[0], own[1], own[2]}, ownYaw, Source::Script};
            if (inCameraZone(s.pos))
                return s;
        }
        s.yaw = otherYaw;
        s.source = Source::Beside;
        Beside(other, otherYaw, s.pos);
        if (inCameraZone(s.pos))
            return s;
        return {{other[0], other[1], other[2]}, otherYaw, Source::OnOther};
    }

    // The cut a demo's end sets (0x618C10's argument at 0x608596 / 0x60864F), or the room start's
    // (the scene's +0x10 that 0x60E290 takes): the game's own when it is one, else the one the caller
    // found at a player's position (-1 if none), else cut 0. Only ever differs from the game's where
    // the game would assert.
    inline uint32_t SafeCameraCut(uint32_t cut, int32_t otherCut)
    {
        if (cut < kCameraCuts)
            return cut;
        if (otherCut >= 0 && static_cast<uint32_t>(otherCut) < kCameraCuts)
            return static_cast<uint32_t>(otherCut);
        return 0;
    }
}
