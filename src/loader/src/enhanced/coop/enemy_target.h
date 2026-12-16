#pragma once

// Co-op (issue #139): the enemies' forced target, as pure logic (Jan 28 2025 build). See the Co-op
// wiki page, "Puppet collision and enemy targets" and "Resync or join during a grab".
//
// Every class's target choice (zombie 0x421B20, Plague Crawler 0x444470, Cerberus 0x4D9010, crow
// 0x439E90, leech 0x49FE90, Mimicry Marcus 0x4B15F0) takes the controlled player (sPlayer+0x2C) and
// the partner (sPlayer+0x3C). Without a forced target the nearer one wins (a missing partner never
// does). With one, two attr bits name a character, and the class picks the controlled unit when
// that character is the controlled one, else the partner, with no NULL check:
//   zombie       attrC (+0x6848) & 6: & 2 Rebecca, else Billy; then target+0x44 is read (0x421D27)
//   Crawler      attrC & 6: & 2 Rebecca, else Billy; asserts "mpTarget != nullptr" (uEnemy2c.cpp)
//   Cerberus, crow, Marcus   attrC & 3: & 1 Rebecca, else Billy (stored only)
//   Proto-Tyrants (0x37, 0x38, 0x475E20)   attrC & 3: & 1 Rebecca, else Billy; each attack's first
//                step sets it from its target's character
//   leech        attrB (+0x6844) & 0xC: & 4 Rebecca, else Billy (stored only)
// The character is the controlled unit's char id (0x522AF0): 1..3 Rebecca, 5 and 7 Billy.
//
// A puppet takes these bits from the owner's state. While this PC's unit of the named character
// isn't there (a resync or mid-game join whose record spawned no Billy: the guest kept Rebecca and no
// partner), the zombie crashed. ForcedBitsToDrop says which bits to leave out until it is.

#include <cstdint>

namespace enhanced::coop::enemy
{
    // Where a class keeps its forced target bits.
    struct TargetRule
    {
        uint8_t word = 0;        // attr word index (+0x6840 + word * 4)
        uint32_t forced = 0;     // any of these: the target is forced
        uint32_t rebecca = 0;    // with this: the forced target is Rebecca, else Billy
    };

    constexpr bool IsRebeccaCharId(uint32_t charId) { return charId >= 1 && charId <= 3; }

    constexpr bool IsZombieTypeId(int t) { return (t >= 0x10 && t <= 0x1A) || (t >= 0x50 && t <= 0x6B); }

    // The rule for an arranged enemy type, or false for a class without a forced target by character
    // (the Hunter 0x44C8C0 and Eliminator 0x47FC00 check their target for NULL; the bosses differ).
    constexpr bool TargetRuleOf(int type, TargetRule& rule)
    {
        if (IsZombieTypeId(type) || (type >= 0x2C && type <= 0x2E))
        {
            rule = TargetRule{2, 0x6, 0x2};
            return true;
        }
        if (type == 0x2A || type == 0x2B || type == 0x43 || type == 0x37 || type == 0x38)
        {
            rule = TargetRule{2, 0x3, 0x1};
            return true;
        }
        if (type >= 0x40 && type <= 0x42)
        {
            rule = TargetRule{1, 0xC, 0x4};
            return true;
        }
        return false;
    }

    enum class ForcedTarget : uint8_t
    {
        None,       // no forced target: the nearer player wins
        Controlled, // the controlled unit (sPlayer+0x2C)
        Partner,    // the partner unit (sPlayer+0x3C)
    };

    // The unit a class forces for its attr word, with the controlled unit's char id.
    constexpr ForcedTarget ForcedTargetOf(const TargetRule& rule, uint32_t attr, uint32_t controlledCharId)
    {
        if ((attr & rule.forced) == 0)
            return ForcedTarget::None;
        bool wantRebecca = (attr & rule.rebecca) != 0;
        return wantRebecca == IsRebeccaCharId(controlledCharId) ? ForcedTarget::Controlled : ForcedTarget::Partner;
    }

    // A puppet's last attacker (+0x6860) on this PC, from the owner's lastAttacker character (1 Rebecca,
    // 2 Billy; 0 none, 3 something else). The death report (0x4C81B0, from the update's base 0x4CBFD0
    // once the owner's state & 8 arrives) passes it to the kill statistics 0x417BF0, which count a kill
    // (u16 sGameInfo+0x38+0x12) only when it is the controlled unit: so the player who killed it counts
    // it on its own PC, and the owner, whose attacker was that player's puppet, doesn't.
    enum class AttackerUnit : uint8_t
    {
        None,    // null
        Local,   // our controlled unit (sPlayer+0x2C)
        Partner, // the other player's puppet (sPlayer+0x3C)
    };

    constexpr AttackerUnit AttackerOnThisPc(uint8_t lastAttacker, uint8_t localCharacter)
    {
        if (lastAttacker != 1 && lastAttacker != 2)
            return AttackerUnit::None;
        return lastAttacker == localCharacter ? AttackerUnit::Local : AttackerUnit::Partner;
    }

    // Whether a class keeps the attacker of its last hit in a field that its own routines read with no NULL
    // check (a sweep of every enemy class's hit entry, Jan 28 2025 build): the Plague Crawler (0x2C..0x2E,
    // uEnemy2c::mpHitBy +0x6A50, set only by its hit entry 0x442B68). A puppet's hits go to the owner, so it
    // stayed NULL, and the owner's death copied to the puppet (routine 2 sub 4, a shotgun kill) faced it:
    // the guest crashed at 0x522AF0 from 0x43ED61 (sh2f, 16 Dec 2026). Its damage routines (damageLarge
    // 0x43E400) read it too, for a taken-over crawler. The others' such fields (0x2B +0x6ABC, 0x31 +0x6A48,
    // 0x34 +0x6B20, 0x43 +0x6FE4) are read only inside their hit entries.
    constexpr bool KeepsHitBy(int type) { return type >= 0x2C && type <= 0x2E; }

    // The unit such a field is given on this PC: the killer the owner reports, else this PC's controlled
    // unit, else the partner. Only a NULL one is never given.
    constexpr AttackerUnit HitByOnThisPc(AttackerUnit killer, bool haveLocal, bool havePartner)
    {
        if (killer == AttackerUnit::Local && haveLocal)
            return AttackerUnit::Local;
        if (killer == AttackerUnit::Partner && havePartner)
            return AttackerUnit::Partner;
        return haveLocal ? AttackerUnit::Local : havePartner ? AttackerUnit::Partner : AttackerUnit::None;
    }

    // Whether a puppet reported dead in `routine` waits (driven by the owner's states) before its
    // death state is copied and its own routines run. A giant spider (0x34) shot off a wall or the
    // ceiling is reported in routine 1 (sub 17 of the ceiling's table, its fall), a live routine:
    // run on the puppet, it went on to a sub past the table's end and called 0x44A00000 (dm00, Dec
    // 2026). Its death routine (2) follows a few frames later.
    constexpr bool DeathCopyWaits(uint8_t type, uint8_t routine) { return type == 0x34 && routine == 1; }

    // Whether this PC holds an enemy's AI (skips its routines 1..4) because it has no player to act on.
    // The enemy sync knows only this PC's room: a unit in another loaded scene (the other player's room,
    // which a save record with the players apart loads as the partner's scene) is no puppet, so the game
    // ran its AI there with only the other player's parked puppet in its room. The Queen Leech's routine
    // 1 (0x4C24D0..0x4C251E) re-runs its sub until the sub sets a step, and its sub 16 waits for a target
    // that its slot fill (0x4C1540: players in its scene only) never finds: the guest that rejoined in tr21
    // while the host fought in pl18 hung there (Dec 2026). That room is the other PC's (or nobody's) to run.
    // `here`: a player of this PC (our unit or the partner) in the unit's scene and not parked.
    constexpr bool HoldAiWithoutPlayer(bool puppet, bool inLocalRoom, bool controlledHere, bool partnerHere)
    {
        return !puppet && !inLocalRoom && !controlledHere && !partnerHere;
    }

    // Whether this PC holds an enemy's AI because its room is the one this PC's player is coming into while the other
    // player is in it already: the room's units are this PC's fresh spawns from its own (stale) records until the
    // enemy sync, at the first playable frame, takes them over from the other PC's hand-off or makes them puppets.
    // Until then the game ran their AI: the host that came into sh15 had the crawler the guest had killed up and
    // crawling at its spawn point for two frames before the takeover laid it down (16 Dec 2026).
    // `controlledHere`: our controlled unit is in the unit's scene; `peerInRoom`: the enemy sync has the other player
    // in the unit's room.
    constexpr bool HoldAiEntering(bool puppet, bool inLocalRoom, bool controlledHere, bool peerInRoom)
    {
        return !puppet && !inLocalRoom && controlledHere && peerInRoom;
    }

    // The forced bits of `attr` to leave out while the unit they name is missing here (0: keep all).
    // Without a controlled unit the target choices return before choosing, so nothing is read; the
    // bits are dropped anyway, as nothing can be targeted.
    constexpr uint32_t ForcedBitsToDrop(const TargetRule& rule, uint32_t attr, uint32_t controlledCharId, bool haveControlled,
                                        bool havePartner)
    {
        switch (ForcedTargetOf(rule, attr, controlledCharId))
        {
        case ForcedTarget::Controlled:
            return haveControlled ? 0 : attr & rule.forced;
        case ForcedTarget::Partner:
            return haveControlled && havePartner ? 0 : attr & rule.forced;
        default:
            return 0;
        }
    }

    // A takeover after a walk-out: on the new owner the departed player's unit is the partner, parked below the
    // floor, and an enemy taken over mid-attack can still go for it (its target field, its forced bits). The
    // Proto-Tyrant's attack re-inited at the takeover locked onto that character (attrC from its target field) and
    // went for the parked unit for ~4 s (pl13, 16 Dec 2026). What the new owner changes before the re-init:
    struct DepartedRetarget
    {
        bool field = false; // the target field held the departed unit: it gets our controlled unit
        uint32_t drop = 0;  // forced bits naming the departed character, left out
    };

    // `fieldIsDeparted`: the class's target field holds the partner's unit. Only while the partner is not in the
    // enemy's room (parked, or in another room) and our controlled unit is.
    constexpr DepartedRetarget RetargetFromDeparted(bool hasRule, const TargetRule& rule, uint32_t attr, uint32_t controlledCharId,
                                                    bool fieldIsDeparted, bool partnerHere, bool controlledHere)
    {
        DepartedRetarget r;
        if (partnerHere || !controlledHere)
            return r;
        r.field = fieldIsDeparted;
        if (hasRule)
            r.drop = ForcedBitsToDrop(rule, attr, controlledCharId, true, false);
        return r;
    }
}
