#pragma once

// Co-op: the puppet's "held" bits (+0x16EC 0x100 / 0x200) and grab phase (+0x69CC) follow the remote
// player's real state (no game code here; coop_game_test).
//
// The player's damage and grab states set +0x16EC 0x100 and 0x200 and the status +0x68C4 0x180 when
// they start (0x4FD022 0x528EE0(0x101), 0x4FD02E 0x512E90(0x180), 0x4FD07A 0x528EE0(0x200), ...),
// clear 0x200 on the way (e.g. 0x4FD28E) and end through 0x516440, which clears +0x16EC 0x301, the
// status 0x1C0 (with the mask *0xDCEBE8 = 0x3000), the attacker +0x68FC and goes back to
// changeState(0, 0, 0) (or 0x500C46 for some: changeState(0, 0, 2), 0x528EC0(0x100)). Zombies don't
// start an attack or a grab on a target with +0x16EC 0x100 or 0x200 (0x41A14D, 0x41B1A3, 0x41BA4C,
// 0x41BD46, 0x422369, timer 0x41F19F). With the status 0x100 set, the damage entry 0x512570 only takes
// life (0x50FB30, never below 1) and returns 1: no reaction, no attacker stored (0x512791). The grab
// phase is only read by the damage states (0x50DFC0) and is reset to 0 by every full damage entry
// (0x512A7D).
//
// On the room owner's PC an enemy's hit on the puppet runs the damage entry there too (so the enemy's
// attack goes on, enemy_glue EnemyPlayerDamage), which sets all of these, but the puppet's think state
// is put back at once, so 0x516440 never runs: after its first grab the puppet kept +0x16EC 0x300,
// status 0x180 and grab phase 1, and the owner's zombies never went for that player again (wiki
// Co-op "Player push").
//
// Here the puppet is held while:
//   * the remote player is in a damage or death state (PlayerState kStateDamage / kStateDying), or
//   * a local enemy just hit it (the game set the bits, or changed the grab phase, while they were
//     clear) and the remote player's state has not shown the hit yet (kConfirmMs at most: the hit
//     travels as PlayerHit, the state comes back ~a round trip later; a hit the remote PC dropped
//     ends there). Without this a second zombie could start a grab in that gap.
// While held the bits are kept set (the status is left as the game has it). When it stops being held
// (and on the first driven frame) the puppet gets 0x516440's reset of these: the bits cleared, the
// status 0x1C0 cleared, the grab phase 0 (as the next damage entry would) and the attacker null. The
// reset runs once, at that edge: a grabbing enemy that still writes phases afterwards is not fought.

#include <cstdint>

namespace enhanced::coop::held
{
    constexpr uint32_t kHeldBits = 0x300;    // +0x16EC: damage (0x100) and grab (0x200) states
    constexpr uint32_t kHeldStatus = 0x1C0;  // +0x68C4: what 0x516440 clears besides the mask (0x80, 0x100 damage, 0x40)
    constexpr uint32_t kConfirmMs = 1500;    // a local hit holds the puppet this long without the remote's state

    // The partner AI's routines (cPlayerSubThink +0xD0, SubThinkTable 0xD89988) that read the unit's target
    // (+0x68FC, cleared by the release above) with no null check: 4, the escape (0x4EEB50; its
    // getSubThinkParam(unit, null) asserts cPlayerSubThink.cpp:1867 "target != nullptr" at 0x4F4E9B), and 5,
    // the fight (0x4EF702 reads it). Only the game's checkTarget (0x50B6A0) puts the AI there, and always with a
    // target. When the loader clears the target of a unit the AI runs (or hands one to the AI), these start again
    // from routine 0, as their own ways out do (0x4EF3DD).
    constexpr bool AiRoutineNeedsTarget(int32_t routine) { return routine == 4 || routine == 5; }

    enum class Why : uint8_t
    {
        None,
        Remote,    // the remote player is in a damage or death state
        LocalHit,  // a local enemy hit it; the remote state hasn't shown it yet
        Released,  // the remote player left the state (or the local hit wasn't confirmed)
        Expired,   // a local hit the remote state never showed
    };

    inline const char* WhyText(Why w)
    {
        switch (w)
        {
        case Why::Remote: return "the remote player is in a damage state";
        case Why::LocalHit: return "an enemy here hit it";
        case Why::Released: return "the remote player left the damage state";
        case Why::Expired: return "the remote state never showed the hit";
        default: return "-";
        }
    }

    struct Frame
    {
        bool remoteHeld = false;  // the remote PlayerState: kStateDamage or kStateDying
        uint32_t bits = 0;        // the puppet's +0x16EC now (before this frame's write)
        uint32_t phase = 0;       // the puppet's +0x69CC now
        uint32_t nowMs = 0;
    };

    struct Action
    {
        bool held = false;        // the puppet should have kHeldBits
        bool setBits = false;     // write: +0x16EC |= kHeldBits
        bool clearBits = false;   // write: +0x16EC &= ~kHeldBits
        bool release = false;     // 0x516440's reset: status &= ~kHeldStatus, +0x69CC = 0 (and the grab-event
                                  // baseline with it), attacker = null
        bool changed = false;     // held changed this frame (log it)
    };

    class Mirror
    {
    public:
        bool Held() const { return held_; }
        Why LastWhy() const { return why_; }

        // Once per driven frame.
        Action Update(const Frame& f)
        {
            Action a;
            bool bitsSet = (f.bits & kHeldBits) != 0;
            // The game set the bits, or a grab phase was written, since the last frame we enforced
            // "free": a local enemy's hit (the first frame only reads, it doesn't count).
            bool localHit = known_ && !held_ && (bitsSet || f.phase != lastPhase_);
            if (localHit)
            {
                pending_ = true;
                pendingSince_ = f.nowMs;
            }
            Why why = Why::None;
            bool expired = false;
            if (pending_ && (f.remoteHeld || f.nowMs - pendingSince_ >= kConfirmMs))
            {
                // Confirmed (the remote state drives it from now on) or never confirmed.
                expired = !f.remoteHeld;
                pending_ = false;
            }
            bool held = f.remoteHeld || pending_;
            if (held)
                why = f.remoteHeld ? Why::Remote : Why::LocalHit;
            else
                why = expired ? Why::Expired : Why::Released;
            a.held = held;
            a.changed = known_ && held != held_;
            if (a.changed)
                why_ = why;
            // Leaving the held state (or free on the first frame): the game's release, once.
            a.release = !held && (held_ || !known_);
            held_ = held;
            a.setBits = held && (f.bits & kHeldBits) != kHeldBits;
            a.clearBits = !held && bitsSet;
            lastPhase_ = a.release ? 0 : f.phase;
            known_ = true;
            return a;
        }

        // The puppet stops being driven (or starts again): the next frame only reads.
        void Reset()
        {
            *this = Mirror();
        }

    private:
        bool known_ = false;
        bool held_ = false;
        bool pending_ = false;
        uint32_t pendingSince_ = 0;
        uint32_t lastPhase_ = 0;
        Why why_ = Why::None;
    };
}
