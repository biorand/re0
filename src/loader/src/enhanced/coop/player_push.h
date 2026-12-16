#pragma once

// Co-op: whether the other player's character (the network-driven partner, "the puppet") is solid
// for this player's character, and when it is not (no game code here; coop_game_test).
//
// The game's chara push-out (0x528760, wiki Co-op "Puppet collision and enemy targets") only moves
// the unit it runs for: each unit is pushed out of the others by its own collision move. Its position
// comes from the network on the puppet, so the loader turns the puppet's own push-out and its
// put-back overlap test off (call-site hooks): the puppet is never moved here. What is left is this
// player's push-out against the puppet, which runs while the puppet's +0x16EC bit 0x1 ("not solid")
// is clear. Both shapes have weight 10, so this player takes the "equal weights" share of the
// overlap: blocked as by a zombie. Each PC moves only its own character, so each player is blocked
// by where the other one was ~interp_delay ago.
//
// The puppet is not solid (bit 0x1 set) when the push would hurt:
//   * Ghost: they overlap after a jump of this player's character (a door, a warp, a teleport onto
//     the other one), the centres are too close for the push to have a direction (it pushes up), one
//     of them is grabbed or hit (its own +0x16EC bits 0x100/0x200 or think state 2/3; the other
//     player's from its PlayerState flags), or this player has pushed
//     into a puppet that does not move for kStallMs (a doorway). They pass through each other until
//     they are apart (kApartMargin beyond touching), then the puppet is solid again.
//   * GiveWay: the puppet jumped onto this player's character (it came through a door or was
//     teleported onto it, the join placement). This player's character steps away from it at
//     kGiveWayStep per frame through the stage collision (the loader adds the step to its move), the
//     way the AI partner gives way: away from the puppet, or forward when the two centres are on top
//     of each other (it came in through that door), until they are apart (as a Ghost ends, so the
//     other PC's Ghost ends too). Without progress for kNoProgressMs (a wall) it becomes a Ghost.

#include <cmath>
#include <cstdint>

namespace enhanced::coop::push
{
    // Contact: the two hit-shape radii (Rebecca 22, Billy 28). Walking is ~10 units per frame (30 fps).
    constexpr float kJump = 75.0f;           // a move this long in one frame is a jump (door, warp, teleport)
    constexpr float kDegenerate = 4.0f;      // centres closer than this: the push has no direction
    constexpr float kApartMargin = 6.0f;     // a Ghost ends this far beyond touching
    constexpr float kGiveWayStep = 6.0f;     // per frame (delta 1), ~180 units/s
    constexpr uint32_t kNoProgressMs = 600;  // a GiveWay that gains less than kProgress in this time
    constexpr float kProgress = 3.0f;
    constexpr uint32_t kStallMs = 1000;      // pushing into a puppet that doesn't move for this long (2500 until 16 Dec 2026)
    constexpr float kStallMove = 20.0f;      // the puppet moved: the stall starts again
    constexpr float kStallTouch = 4.0f;      // "in contact" for the stall: touching + this

    enum class Mode : uint8_t
    {
        Solid,   // bit 0x1 clear: the game's push-out blocks this player
        Ghost,   // bit 0x1 set: pass through until apart
        GiveWay, // bit 0x1 set: this player's character steps away from the puppet
    };

    enum class Why : uint8_t
    {
        None,
        Absent,     // the puppet is not in this player's room (or not driven)
        Apart,      // a Ghost or GiveWay ended: apart
        Arrived,    // this player's character jumped onto the puppet
        PuppetJump, // the puppet jumped onto this player's character
        Degenerate, // centres on top of each other
        Held,       // a grab or a damage state on either
        Stall,      // pushed into a puppet that does not move
        NoProgress, // a GiveWay against a wall
    };

    inline const char* WhyText(Why w)
    {
        switch (w)
        {
        case Why::Absent: return "absent";
        case Why::Apart: return "apart";
        case Why::Arrived: return "this player arrived on it";
        case Why::PuppetJump: return "it arrived on this player";
        case Why::Degenerate: return "centres on top of each other";
        case Why::Held: return "grab or damage state";
        case Why::Stall: return "pushed into it without it moving";
        case Why::NoProgress: return "no room to give way";
        default: return "-";
        }
    }

    inline const char* ModeText(Mode m)
    {
        return m == Mode::Solid ? "solid" : m == Mode::Ghost ? "not solid (pass through)" : "not solid (giving way)";
    }

    struct Frame
    {
        bool present = false;      // driven, in this player's room and shown (not parked)
        float local[2] = {};       // this player's character, x and z
        float puppet[2] = {};      // the puppet, x and z
        float localYaw = 0.0f;     // forward = (sin yaw, cos yaw) in (x, z)
        float contact = 50.0f;     // the two hit-shape radii added
        float move[2] = {};        // this player's own move last frame, before the push-out (x, z)
        bool localArrived = false; // the first frame with the puppet here, and this player came into the room after the other one
        bool held = false;         // either is grabbed or in a damage state
        uint32_t nowMs = 0;
    };

    class Policy
    {
    public:
        Mode Current() const { return mode_; }
        Why LastWhy() const { return why_; }

        // Once per frame. Returns the mode; LastWhy says why it last changed.
        Mode Update(const Frame& f)
        {
            if (!f.present)
            {
                Set(Mode::Solid, Why::Absent);
                wasPresent_ = false;
                stalling_ = false;
                return mode_;
            }
            float dx = f.local[0] - f.puppet[0], dz = f.local[1] - f.puppet[1];
            float dist = std::sqrt(dx * dx + dz * dz);
            bool touching = dist < f.contact;
            bool puppetJump = !wasPresent_ || Dist(f.puppet, lastPuppet_) > kJump;
            bool localJump = f.localArrived || (wasPresent_ && Dist(f.local, lastLocal_) > kJump);
            bool startOverlap = touching && (!wasTouching_ || !wasPresent_);
            if (f.held)
                Set(Mode::Ghost, Why::Held);
            else if (mode_ == Mode::Solid)
            {
                if (startOverlap && localJump)
                    Set(Mode::Ghost, Why::Arrived);
                else if (startOverlap && puppetJump)
                    StartGiveWay(dist, f.nowMs);
                else if (touching && dist < kDegenerate)
                    Set(Mode::Ghost, Why::Degenerate);
                else if (Stalled(f, dx, dz, dist))
                    Set(Mode::Ghost, Why::Stall);
            }
            else if (mode_ == Mode::GiveWay)
            {
                if (dist >= f.contact + kApartMargin)
                    Set(Mode::Solid, Why::Apart);
                else if (localJump)
                    Set(Mode::Ghost, Why::Arrived);
                else if (dist >= bestDist_ + kProgress)
                {
                    bestDist_ = dist;
                    progressMs_ = f.nowMs;
                }
                else if (f.nowMs - progressMs_ >= kNoProgressMs)
                    Set(Mode::Ghost, Why::NoProgress);
            }
            else if (dist >= f.contact + kApartMargin)
                Set(Mode::Solid, Why::Apart);
            if (mode_ != Mode::Solid)
                stalling_ = false;
            // The step for GiveWay: away from the puppet, or forward when the centres coincide.
            if (mode_ == Mode::GiveWay)
            {
                float amount = f.contact + kApartMargin - dist + 1.0f;
                amount = amount < kGiveWayStep ? amount : kGiveWayStep;
                if (dist >= kDegenerate)
                {
                    step_[0] = dx / dist * amount;
                    step_[1] = dz / dist * amount;
                }
                else
                {
                    step_[0] = std::sin(f.localYaw) * amount;
                    step_[1] = std::cos(f.localYaw) * amount;
                }
            }
            else
                step_[0] = step_[1] = 0.0f;
            wasPresent_ = true;
            wasTouching_ = touching;
            lastLocal_[0] = f.local[0];
            lastLocal_[1] = f.local[1];
            lastPuppet_[0] = f.puppet[0];
            lastPuppet_[1] = f.puppet[1];
            return mode_;
        }

        // The GiveWay step for this frame (x, z), at delta 1; zero in the other modes.
        const float* Step() const { return step_; }

        bool Solid() const { return mode_ == Mode::Solid; }

        void Reset()
        {
            *this = Policy();
        }

    private:
        static float Dist(const float* a, const float* b)
        {
            float x = a[0] - b[0], z = a[1] - b[1];
            return std::sqrt(x * x + z * z);
        }

        void Set(Mode m, Why w)
        {
            if (m != mode_)
            {
                mode_ = m;
                why_ = w;
            }
        }

        void StartGiveWay(float dist, uint32_t now)
        {
            Set(Mode::GiveWay, Why::PuppetJump);
            bestDist_ = dist;
            progressMs_ = now;
        }

        // Pushing into a puppet in contact that has not moved kStallMove since the push began.
        bool Stalled(const Frame& f, float dx, float dz, float dist)
        {
            float mv = std::sqrt(f.move[0] * f.move[0] + f.move[1] * f.move[1]);
            // Into it: the move points at the puppet (local - puppet is (dx, dz)).
            bool pushing = dist < f.contact + kStallTouch && mv > 0.5f && (f.move[0] * dx + f.move[1] * dz) < 0.0f;
            if (!pushing)
            {
                stalling_ = false;
                return false;
            }
            if (!stalling_ || Dist(f.puppet, stallAt_) > kStallMove)
            {
                stalling_ = true;
                stallSince_ = f.nowMs;
                stallAt_[0] = f.puppet[0];
                stallAt_[1] = f.puppet[1];
                return false;
            }
            return f.nowMs - stallSince_ >= kStallMs;
        }

        Mode mode_ = Mode::Solid;
        Why why_ = Why::None;
        bool wasPresent_ = false;
        bool wasTouching_ = false;
        float lastLocal_[2] = {};
        float lastPuppet_[2] = {};
        float bestDist_ = 0.0f;
        uint32_t progressMs_ = 0;
        bool stalling_ = false;
        uint32_t stallSince_ = 0;
        float stallAt_[2] = {};
        float step_[2] = {};
    };
}
