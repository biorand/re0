#pragma once

// Co-op story sync (issue #139, milestone M6, Plan tasks 31-36). Pure C++: the glue hooks the
// trigger start, the event ops and the split ops, asks these classes what to do and does it. Nothing
// here touches game memory, so the tests run anywhere. Wire format: story_format.h. Design: wiki
// Co-op-Network "Story sync (design)"; splits: Billy-and-Rebecca-Splits "Co-op policy".
//
//   TriggerAuthority  which PC runs a room trigger (0x57F800 hook); replays the peer's triggers once
//   EventBarrier      Demo_Start / PlayMovie: hold both PCs, pull the other player, release together,
//                     skip vote, end barrier, timeouts, disconnect (host coordinates)
//   SplitPolicy       data table: story split op -> co-op action; roles (play / spectate / wait)
//   GameOverPolicy    either player dying ends the game on both PCs
//   StorySync         the four together, one OnMessage for the glue
//
// Glue (see the wiki for addresses):
//   0x57F800 hook (only when 0x57F840 says the trigger isn't running):
//       switch (story.Triggers().OnLocalTrigger(room, i, type, subject, now, out))
//       { RunLocal / RunAndBroadcast: original; Suppress: return 0 }
//   Demo_Start 0x571890 / PlayMovie 0x56E180 entry, while the thread's step (+0x38) is 0:
//       switch (story.Barrier().OnLocalOp(op, now, out)) { Hold: return 0; Run: original;
//                                                          SkipOp: return 1 (already shown) }
//   end of a held event (the op returned done, or a direct playback ended):
//       if (story.Barrier().OnLocalEnd(now, out)) keep the player paused this frame
//   CharChange / CharChange2 / TraceOff / TraceOn / SubMove / SubDelete / SubPause / SubContinue /
//   SubAreaCheck / TraceCheck / TimeAttack / GameOver handlers:
//       SplitOutcome o = story.Splits().OnLocalOp(room, trigger, op, flags, out); act on o
//   local character died (0x5ADCA0 for the local unit): story.GameOver().OnLocalDeath(...)
//   every frame: story.Update(now, out, apply); act on apply.

#include "combat_format.h"
#include "object_mirror.h"
#include "story_format.h"
#include "sync_format.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <vector>

namespace enhanced::coop::story
{
    using sync::Other;
    using sync::Outbox;

    // Characters as in enemy_format.h / PlayerState: 1 Rebecca, 2 Billy.
    inline constexpr uint8_t kRebecca = 1;
    inline constexpr uint8_t kBilly = 2;

    // Room owner, as RoomOwnership (room_sync.h): the host owns a room both players are in and every
    // room nobody is in; the guest owns a room only it is in.
    inline Player RoomOwner(const uint16_t rooms[2], uint16_t room)
    {
        if (room == rooms[1] && room != rooms[0])
            return Player::Guest;
        return Player::Host;
    }

    // ---- Trigger authority (Plan task 31) ---------------------------------------------------------

    inline constexpr uint32_t kSubjectAnyChara = 0x10000;
    inline constexpr uint32_t kSubjectControlled = 0x20000;
    inline constexpr uint32_t kSubjectPartner = 0x30000;

    // ---- Partner zones that set a story flag (M8) ---------------------------------------------------
    //
    // pl0d T7/T8 (flag 269, read by the examine pl0d T6) and sh0e T12/T13 (flag 147, read by the
    // examine sh0e T10, Billy's lift crank) are a type 4 / type 5 pair on the partner (0x30000): "the
    // partner stands in zone p1". The flag is synced, so one PC writes it, the room owner (RoomAuto),
    // and there the partner is the other player: the flag said whether the NON-owner's character is in
    // the zone. The guest examining with the host on the lift got "The lift looks usable." (flag 147 =
    // 0, M8 in game). The examiner needs "my partner is in the zone"; the examine's own zone is apart
    // from the pair's, so the examiner itself isn't in it, and "either character is in the zone" is the
    // same thing for whichever player examines. On the owner these four conditions are evaluated for
    // both characters (cond 4 0x564200 and cond 5 0x564410 are pure reads of the record's subject,
    // +0x0C): type 4 is true while either is inside, type 5 while the controlled one is in the room
    // outside the zone and the partner isn't inside. Rows per room id (bgchange variants: sh0e 50 /
    // sh2e 82 / sh30 84 / sh31 85, pl0d 154 / pl1b 168).
    struct ZoneTrigger
    {
        uint16_t room;
        uint8_t index;
    };
    inline constexpr ZoneTrigger kEitherCharacterZones[] = {
        {154, 7}, {154, 8}, {168, 7}, {168, 8},                     // pl0d / pl1b T7 / T8: flag 269
        {50, 12}, {50, 13}, {82, 12}, {82, 13}, {84, 12}, {84, 13}, // sh0e / sh2e / sh30 T12 / T13: flag 147
        {85, 12}, {85, 13},                                         // sh31
    };
    inline bool EitherCharacterZone(uint16_t room, uint8_t index)
    {
        for (const ZoneTrigger& z : kEitherCharacterZones)
            if (z.room == room && z.index == index)
                return true;
        return false;
    }
    // type 4: partner or controlled inside; type 5: the controlled one outside (cond 5 with the
    // controlled subject: in this room, not in the zone) and the partner not inside.
    inline bool EitherCharacterCondition(uint8_t type, bool partnerInside, bool controlledInside, bool controlledOutside)
    {
        if (type == 4)
            return partnerInside || controlledInside;
        return controlledOutside && !partnerInside;
    }

    // Condition type -> class, for the 45 types of 0xD97368 (Room-Script-Format section 5). Data,
    // so it can be revised; per-trigger exceptions go in TriggerConfig::overrides.
    //   Action: 1 action in zone, 2 examine, 8 use item in zone, 30 hookshot, 31 door.
    //   Local:  18 room load init, 35 camera cut, 36 post-door init.
    //           Each PC must run these for its own copy of the room, or a player who walks into a
    //           room the other is already in would get it unset.
    //   PlayerAuto: 6 camera cut p1 active (0x564620: the controlling player's camera); 4/5 with
    //           subject "controlled".
    //   RoomAuto: everything else (12 the room's p1-th enemy is dead (0x564D00; tr0f T05: Marcus
    //           dead -> Billy joins), flags 11, enemies 25, objects 26/27/34/40, either character 14/15,
    //           partner-subject zones, pickups 10/17, ticks 37, unknown types).
    inline TriggerClass ClassifyTrigger(uint8_t type, uint32_t subject)
    {
        switch (type)
        {
        case 1:
        case 2:
        case 8:
        case 30:
        case 31:
            return TriggerClass::Action;
        case 18:
        case 35:
        case 36:
            return TriggerClass::Local;
        case 6:
            return TriggerClass::PlayerAuto;
        case 4:
        case 5:
            return (subject & 0xFFFF0000u) == kSubjectControlled ? TriggerClass::PlayerAuto : TriggerClass::RoomAuto;
        default:
            return TriggerClass::RoomAuto;
        }
    }

    // bgchange flags (bgchange.bct2) whose every writer also runs CheckBgChange (0x569270): in single-
    // player the room of the controlled character and the partner's swap to the new variant at once.
    // The writer's trigger runs on one PC; the other PC's player, in another room, gets only the flag
    // (tr11 T3's power, flag 92: Billy stayed in tr22, and tr15's door worked only after he went out
    // and came back, 16 Dec 2026). That PC runs CheckBgChange itself when one of these arrives
    // (story_glue PumpBgChange). 129 (sh07 / sh1c: the observatory's dome) is in: its writers sh07 T7-T9 swap,
    // and bt00 T4 only sets it again on the Training Facility's first visit. The six left out keep the old
    // variant until the next load, as in single-player, because their writer doesn't swap anybody's room: 88 has
    // no writer (tr14 is a stub without a scene), 192 is dm02 T5's (the fall: Billy stays in dm02 as it was),
    // 242 / 282 swap bt02 in bt02 T5 itself (the same room: the rest of its script after Demo 179 runs on the
    // other PC) and not from bt04 T4 / T5, 247 is bt02 T14's (the Proto-Tyrant's death), 253 is pl0b T6's (pl11 is
    // only reached by that lift).
    // GENERATED by tools/coop/trigger-audit (`cpp`; tr07 T7, the new game's set-up, and bt00 T4 don't count).
    inline constexpr uint16_t kLiveBgChangeFlags[] = {
        22, 26, 64, 65, 78, 92, 94, 110, 129, 144, 149, 152, 165, 166, 172, 173, 174, 178, 212, 213, 214, 216, 233, 234, 241, 243, 250, 261, 270, 279, 401,
    };
    inline bool LiveBgChangeFlag(uint16_t id)
    {
        for (uint16_t f : kLiveBgChangeFlags)
            if (f == id)
                return true;
        return false;
    }

    // #8 BasementRescue: every sh*/dm* room has a T1 (type 11: flag 10 set, flag 284 clear) that
    // starts Billy's 5:00 run (TimeAttack 9000) and shows him the map (EventProcWait 31) once he has
    // control after Rebecca's fall. dm02 T5 sets flag 10 before the fall's Movie 17 / Demo 57 /
    // Movie 18 and hands control to Billy (CharChange2) only after them. The flag reaches the Billy
    // PC at once, and there Billy always has control: its T1 started the timer and opened the map
    // before the movies, and the event's direct playbacks then ran in the map phase and never
    // finished. On the Billy PC the trigger waits until Rebecca's player spectates (that
    // CharChange2's KeepOwn).
    inline constexpr uint32_t kFallFlag = 10, kRunStartedFlag = 284;
    inline bool WaitsForRebeccaOut(uint8_t type, uint32_t p1, uint32_t p2) { return type == 11 && p1 == kFallFlag && p2 == kRunStartedFlag; }

    enum class TriggerDecision : uint8_t
    {
        RunLocal,        // run, tell nobody (Local class, a replay, or not connected)
        RunAndBroadcast, // run; TriggerFired was queued
        Suppress,        // return 0 from 0x57F800: the room owner (or the peer's replay) runs it
    };

    enum class RemoteTriggerResult : uint8_t
    {
        Replay,          // call 0x57F800(room, index, type) through the hook now
        Duplicate,       // seq already seen
        NotInRoom,       // this PC's player isn't in that room (its effects arrive by state sync)
        AlreadyRan,      // this PC ran the same trigger within the dedupe window
        Disconnected,
        ActionNotReplayed, // an Action trigger (door, examine, item use): its effects come by state
                           // sync; replaying it would walk this player through the door or show the
                           // message, the item screen or the typewriter here too
                           // (TriggerConfig::replayActions). M15: a spectator doesn't replay them either
                           // (it got the host's examine text and pickup prompt, and only its own key
                           // closed them); it follows through doors by the spectator warp, and an event
                           // in the trigger plays here directly, then the rest of its script.
    };

    struct TriggerOverride
    {
        uint16_t room = kNoRoom;
        uint8_t index = kNoTrigger;
        TriggerClass cls = TriggerClass::RoomAuto;
    };

    // Built-in per-trigger classes (after TriggerConfig::overrides). GENERATED from the vanilla room
    // scripts by tools/coop/trigger-audit (`-- <game dir> cpp`); regenerate, don't edit by hand. Of
    // the 1483 active triggers (152 scripts), 13 are PartnerOnly and 120 Local (main game: 13 and 73;
    // the Leech Hunter scripts aren't loaded by the main game). A trigger in a room with bgchange
    // variants gets one row per room id. Handler addresses: wiki Co-op "M6c trigger audit".
    // PartnerOnly: every op reachable from the trigger is control flow, a read, this PC's camera,
    // sound or display, a once-per-room-load local-flag guard, or an op that only changes the AI
    // partner, which in co-op is the other player:
    //   - a character op (ChPosSet, CharAddY, CorrectPos/2, Disp/HideWeapon, PlayerEquip,
    //     ResetAccessary, Player_AnimSet/2, Player_Anim_SetSpeed, Player_Reset/2, NeckRotation,
    //     PlayerDisp, PlayerAnimPause, anim_WaitType) whose subject is 0x30000 (the partner);
    //   - PlayerEventStart n with n = 0, 2 or 6: 0x56B990 calls think vtable +0x48 (unit, n) on both
    //     sPlayer units, and only cPlayerSubThink (0x4F4550, the partner AI) acts on 0, 2, 6
    //     (cPlayerThink 0x4F9A20 only on 1, 4, 8);
    //   - EventProc 33 / 34 / 35 (0x582310 / 0x583F90 / 0x582870): if the partner was left in sh1d /
    //     tr0a / pl17 with the puzzle's flags, playerChange(0), PlayerEventStart 4 / 1 / 8, playerChange(0)
    //     poses it (motion 0x73 / 0x71 / 0x78, think state 15; 34 also poses tr0a's objects 0x28/0x29
    //     with it). zap=0 blocks those playerChange(0) calls, so in co-op they would pose this PC's own
    //     player. tr00 T4 restarted every second and moved the other player back to the brake panel;
    //   - a partner-subject zone trigger that is a controlled-subject zone trigger of the same zone with
    //     the subjects swapped (sh06 T11 = T10's PlayerDamage on the partner): each PC runs the twin for its
    //     own player, and the replay hit the non-owner's player a second time (16 Dec 2026).
    // Local (every PC runs its own, never sent):
    //   - partner-subject zone triggers (types 4/5, 0x30000) that only set a room local flag
    //     (*0xDCBEBC + 0x58, not synced): "the other player stands on the lift / at the spot", read by
    //     the presser's Action trigger, so each PC needs its own copy;
    //   - presentation only: EventProc 19 (0x585640, the sh/dm T3 thunder: two SEs and a blink on the
    //     controlled unit), scene_disp_on (0x56FC90: clears this PC's game-state bit 0x40; type 41 is
    //     "this PC's scene changed", so the PC that came through the door must run it);
    //   - EventProc 39 (0x57EDA0, sh0e T28): sets the room's objects 0x92/0x93 from synced flags;
    //   - object triggers: automatic (no Action condition), and their only effects are obj_move steps
    //     and story flags nothing else reads or sets (kPerPcFlags; clearing them is allowed). They
    //     restart every frame while their condition holds and move the object one step a run: tr08's
    //     powered sliding door (tr15, tr22) opens in T9 / T17 while somebody is in zones 7 / 8 and
    //     closes in T10. A run sent to the other PC is replayed once per streak, so the guest's door
    //     moved one step (16 Dec 2026). Each PC now animates its own door for both characters (the
    //     conditions read sPlayer's main and sub units, the sub being the other player's puppet).
    // EventProc 37 (0x57E860) is a read; any other EventProc id counts as an effect.
    inline constexpr TriggerOverride kBuiltInTriggerClasses[] = {
        {134, 16, TriggerClass::Local}, // bt02 T16 (type 4): partner in zone 5: SetLocalFlag 0
        {140, 16, TriggerClass::Local}, // bt02 T16 (type 4): partner in zone 5: SetLocalFlag 0
        {139, 16, TriggerClass::Local}, // bt02 T16 (type 4): partner in zone 5: SetLocalFlag 0
        {138, 16, TriggerClass::Local}, // bt02 T16 (type 4): partner in zone 5: SetLocalFlag 0
        {134, 17, TriggerClass::Local}, // bt02 T17 (type 5): partner in zone 5: SetLocalFlag 0
        {140, 17, TriggerClass::Local}, // bt02 T17 (type 5): partner in zone 5: SetLocalFlag 0
        {139, 17, TriggerClass::Local}, // bt02 T17 (type 5): partner in zone 5: SetLocalFlag 0
        {138, 17, TriggerClass::Local}, // bt02 T17 (type 5): partner in zone 5: SetLocalFlag 0
        {134, 18, TriggerClass::Local}, // bt02 T18 (type 4): partner in zone 6: SetLocalFlag 1
        {140, 18, TriggerClass::Local}, // bt02 T18 (type 4): partner in zone 6: SetLocalFlag 1
        {139, 18, TriggerClass::Local}, // bt02 T18 (type 4): partner in zone 6: SetLocalFlag 1
        {138, 18, TriggerClass::Local}, // bt02 T18 (type 4): partner in zone 6: SetLocalFlag 1
        {134, 19, TriggerClass::Local}, // bt02 T19 (type 5): partner in zone 6: SetLocalFlag 1
        {140, 19, TriggerClass::Local}, // bt02 T19 (type 5): partner in zone 6: SetLocalFlag 1
        {139, 19, TriggerClass::Local}, // bt02 T19 (type 5): partner in zone 6: SetLocalFlag 1
        {138, 19, TriggerClass::Local}, // bt02 T19 (type 5): partner in zone 6: SetLocalFlag 1
        {136, 11, TriggerClass::PartnerOnly}, // bt04 T11 (type 6): EventProc 35
        {136, 12, TriggerClass::PartnerOnly}, // bt04 T12 (type 6): EventProc 35
        {101, 3, TriggerClass::Local}, // ch02 T3 (type 41): scene_disp_on
        {104, 15, TriggerClass::Local}, // ch05 T15 (type 41): this PC's scene setup: obj_rotate
        {124, 15, TriggerClass::Local}, // ch05 T15 (type 41): this PC's scene setup: obj_rotate
        {123, 15, TriggerClass::Local}, // ch05 T15 (type 41): this PC's scene setup: obj_rotate
        {122, 15, TriggerClass::Local}, // ch05 T15 (type 41): this PC's scene setup: obj_rotate
        {104, 19, TriggerClass::PartnerOnly}, // ch05 T19 (type 6): EventProc 35
        {124, 19, TriggerClass::PartnerOnly}, // ch05 T19 (type 6): EventProc 35
        {123, 19, TriggerClass::PartnerOnly}, // ch05 T19 (type 6): EventProc 35
        {122, 19, TriggerClass::PartnerOnly}, // ch05 T19 (type 6): EventProc 35
        {109, 9, TriggerClass::Local}, // ch0a T9 (type 41): this PC's scene setup: SetBGMFlag
        {110, 12, TriggerClass::Local}, // ch0b T12 (type 41): scene_disp_on
        {126, 12, TriggerClass::Local}, // ch0b T12 (type 41): scene_disp_on
        {112, 10, TriggerClass::PartnerOnly}, // ch0d T10 (type 6): EventProc 35
        {114, 4, TriggerClass::PartnerOnly}, // ch0f T4 (type 6): EventProc 35
        {86, 3, TriggerClass::Local}, // dm00 T3 (type 11): EventProc 19
        {87, 3, TriggerClass::Local}, // dm01 T3 (type 11): EventProc 19
        {88, 3, TriggerClass::Local}, // dm02 T3 (type 11): EventProc 19
        {98, 3, TriggerClass::Local}, // dm02 T3 (type 11): EventProc 19
        {89, 3, TriggerClass::Local}, // dm03 T3 (type 11): EventProc 19
        {89, 7, TriggerClass::PartnerOnly}, // dm03 T7 (type 6): EventProc 33, EventProc 35
        {90, 3, TriggerClass::Local}, // dm04 T3 (type 11): EventProc 19
        {91, 3, TriggerClass::Local}, // dm05 T3 (type 11): EventProc 19
        {92, 3, TriggerClass::Local}, // dm06 T3 (type 11): EventProc 19
        {93, 3, TriggerClass::Local}, // dm07 T3 (type 11): EventProc 19
        {94, 3, TriggerClass::Local}, // dm08 T3 (type 11): EventProc 19
        {95, 3, TriggerClass::Local}, // dm09 T3 (type 11): EventProc 19
        {96, 3, TriggerClass::Local}, // dm0a T3 (type 11): EventProc 19
        {97, 3, TriggerClass::Local}, // dm0b T3 (type 11): EventProc 19
        {142, 8, TriggerClass::Local}, // pl01 T8 (type 4): partner in zone 5: SetLocalFlag 0
        {167, 8, TriggerClass::Local}, // pl01 T8 (type 4): partner in zone 5: SetLocalFlag 0
        {142, 9, TriggerClass::Local}, // pl01 T9 (type 5): partner in zone 5: SetLocalFlag 0
        {167, 9, TriggerClass::Local}, // pl01 T9 (type 5): partner in zone 5: SetLocalFlag 0
        {142, 10, TriggerClass::Local}, // pl01 T10 (type 4): partner in zone 6: SetLocalFlag 1
        {167, 10, TriggerClass::Local}, // pl01 T10 (type 4): partner in zone 6: SetLocalFlag 1
        {142, 11, TriggerClass::Local}, // pl01 T11 (type 5): partner in zone 6: SetLocalFlag 1
        {167, 11, TriggerClass::Local}, // pl01 T11 (type 5): partner in zone 6: SetLocalFlag 1
        {142, 17, TriggerClass::PartnerOnly}, // pl01 T17 (type 35): EventProc 35
        {167, 17, TriggerClass::PartnerOnly}, // pl01 T17 (type 35): EventProc 35
        {148, 10, TriggerClass::PartnerOnly}, // pl07 T10 (type 6): EventProc 35
        {152, 8, TriggerClass::Local}, // pl0b T8 (type 41): this PC's scene setup: SetBGMFlag, EnvBgmSet, obj_move, ObjVisibleType, ObjInvisibleType, clears door flag 408 (per PC)
        {152, 9, TriggerClass::Local}, // pl0b T9 (type 4): partner in zone 1: SetLocalFlag 0
        {152, 10, TriggerClass::Local}, // pl0b T10 (type 5): partner in zone 1: SetLocalFlag 0
        {152, 11, TriggerClass::Local}, // pl0b T11 (type 4): partner in zone 4: SetLocalFlag 1
        {152, 12, TriggerClass::Local}, // pl0b T12 (type 5): partner in zone 4: SetLocalFlag 1
        {153, 6, TriggerClass::Local}, // pl0c T6 (type 4): partner in zone 4: SetLocalFlag 0
        {153, 7, TriggerClass::Local}, // pl0c T7 (type 5): partner in zone 4: SetLocalFlag 0
        {153, 10, TriggerClass::Local}, // pl0c T10 (type 41): scene_disp_on
        {155, 4, TriggerClass::Local}, // pl0e T4 (type 41): scene_disp_on
        {160, 11, TriggerClass::Local}, // pl13 T11 (type 41): this PC's scene setup: anim_settypeend, obj_move, clears door flag 408 (per PC)
        {160, 12, TriggerClass::Local}, // pl13 T12 (type 4): partner in zone 3: SetLocalFlag 0
        {160, 13, TriggerClass::Local}, // pl13 T13 (type 5): partner in zone 3: SetLocalFlag 0
        {160, 14, TriggerClass::Local}, // pl13 T14 (type 4): partner in zone 6: SetLocalFlag 1
        {160, 15, TriggerClass::Local}, // pl13 T15 (type 5): partner in zone 6: SetLocalFlag 1
        {36, 3, TriggerClass::Local}, // sh00 T3 (type 11): EventProc 19
        {77, 3, TriggerClass::Local}, // sh00 T3 (type 11): EventProc 19
        {46, 3, TriggerClass::Local}, // sh00 T3 (type 11): EventProc 19
        {36, 28, TriggerClass::PartnerOnly}, // sh00 T28 (type 6): EventProc 33, EventProc 35
        {77, 28, TriggerClass::PartnerOnly}, // sh00 T28 (type 6): EventProc 33, EventProc 35
        {46, 28, TriggerClass::PartnerOnly}, // sh00 T28 (type 6): EventProc 33, EventProc 35
        {37, 3, TriggerClass::Local}, // sh01 T3 (type 11): EventProc 19
        {38, 3, TriggerClass::Local}, // sh02 T3 (type 11): EventProc 19
        {39, 3, TriggerClass::Local}, // sh03 T3 (type 11): EventProc 19
        {40, 3, TriggerClass::Local}, // sh04 T3 (type 11): EventProc 19
        {41, 3, TriggerClass::Local}, // sh05 T3 (type 11): EventProc 19
        {42, 3, TriggerClass::Local}, // sh06 T3 (type 11): EventProc 19
        {42, 11, TriggerClass::PartnerOnly}, // sh06 T11 (type 4): the partner's copy of T10 (subject 0x20000, zone 5), which each PC runs for its own player
        {43, 3, TriggerClass::Local}, // sh07 T3 (type 11): EventProc 19
        {68, 3, TriggerClass::Local}, // sh07 T3 (type 11): EventProc 19
        {44, 3, TriggerClass::Local}, // sh08 T3 (type 11): EventProc 19
        {45, 3, TriggerClass::Local}, // sh09 T3 (type 11): EventProc 19
        {47, 3, TriggerClass::Local}, // sh0b T3 (type 11): EventProc 19
        {72, 3, TriggerClass::Local}, // sh0b T3 (type 11): EventProc 19
        {71, 3, TriggerClass::Local}, // sh0b T3 (type 11): EventProc 19
        {70, 3, TriggerClass::Local}, // sh0b T3 (type 11): EventProc 19
        {47, 26, TriggerClass::PartnerOnly}, // sh0b T26 (type 6): EventProc 33, EventProc 35
        {72, 26, TriggerClass::PartnerOnly}, // sh0b T26 (type 6): EventProc 33, EventProc 35
        {71, 26, TriggerClass::PartnerOnly}, // sh0b T26 (type 6): EventProc 33, EventProc 35
        {70, 26, TriggerClass::PartnerOnly}, // sh0b T26 (type 6): EventProc 33, EventProc 35
        {48, 3, TriggerClass::Local}, // sh0c T3 (type 11): EventProc 19
        {49, 3, TriggerClass::Local}, // sh0d T3 (type 11): EventProc 19
        {50, 3, TriggerClass::Local}, // sh0e T3 (type 11): EventProc 19
        {85, 3, TriggerClass::Local}, // sh0e T3 (type 11): EventProc 19
        {84, 3, TriggerClass::Local}, // sh0e T3 (type 11): EventProc 19
        {82, 3, TriggerClass::Local}, // sh0e T3 (type 11): EventProc 19
        {50, 28, TriggerClass::Local}, // sh0e T28 (type 11): EventProc 39
        {85, 28, TriggerClass::Local}, // sh0e T28 (type 11): EventProc 39
        {84, 28, TriggerClass::Local}, // sh0e T28 (type 11): EventProc 39
        {82, 28, TriggerClass::Local}, // sh0e T28 (type 11): EventProc 39
        {51, 3, TriggerClass::Local}, // sh0f T3 (type 11): EventProc 19
        {73, 3, TriggerClass::Local}, // sh0f T3 (type 11): EventProc 19
        {52, 3, TriggerClass::Local}, // sh10 T3 (type 11): EventProc 19
        {53, 3, TriggerClass::Local}, // sh11 T3 (type 11): EventProc 19
        {54, 3, TriggerClass::Local}, // sh12 T3 (type 11): EventProc 19
        {55, 3, TriggerClass::Local}, // sh13 T3 (type 11): EventProc 19
        {74, 3, TriggerClass::Local}, // sh13 T3 (type 11): EventProc 19
        {56, 3, TriggerClass::Local}, // sh14 T3 (type 11): EventProc 19
        {57, 3, TriggerClass::Local}, // sh15 T3 (type 11): EventProc 19
        {58, 3, TriggerClass::Local}, // sh16 T3 (type 11): EventProc 19
        {59, 3, TriggerClass::Local}, // sh17 T3 (type 11): EventProc 19
        {60, 3, TriggerClass::Local}, // sh18 T3 (type 11): EventProc 19
        {61, 3, TriggerClass::Local}, // sh19 T3 (type 11): EventProc 19
        {62, 3, TriggerClass::Local}, // sh1a T3 (type 11): EventProc 19
        {63, 3, TriggerClass::Local}, // sh1b T3 (type 11): EventProc 19
        {64, 3, TriggerClass::Local}, // sh1c T3 (type 11): EventProc 19
        {75, 3, TriggerClass::Local}, // sh1c T3 (type 11): EventProc 19
        {65, 3, TriggerClass::Local}, // sh1d T3 (type 11): EventProc 19
        {83, 3, TriggerClass::Local}, // sh1d T3 (type 11): EventProc 19
        {78, 3, TriggerClass::Local}, // sh1d T3 (type 11): EventProc 19
        {66, 3, TriggerClass::Local}, // sh1e T3 (type 11): EventProc 19
        {76, 3, TriggerClass::Local}, // sh1e T3 (type 11): EventProc 19
        {67, 3, TriggerClass::Local}, // sh1f T3 (type 11): EventProc 19
        {0, 4, TriggerClass::PartnerOnly}, // tr00 T4 (type 11): PlayerEventStart 2, ChPosSet 0x30000, HideWeapon 0x30000
        {4, 4, TriggerClass::PartnerOnly}, // tr04 T4 (type 6): EventProc 34
        {28, 4, TriggerClass::PartnerOnly}, // tr04 T4 (type 6): EventProc 34
        {8, 9, TriggerClass::Local}, // tr08 T9 (type 26): obj_move 112/37 (state flags 103/104, per PC)
        {21, 9, TriggerClass::Local}, // tr08 T9 (type 26): obj_move 112/37 (state flags 103/104, per PC)
        {34, 9, TriggerClass::Local}, // tr08 T9 (type 26): obj_move 112/37 (state flags 103/104, per PC)
        {8, 10, TriggerClass::Local}, // tr08 T10 (type 27): obj_move 112/37 (state flags 103/104, per PC)
        {21, 10, TriggerClass::Local}, // tr08 T10 (type 27): obj_move 112/37 (state flags 103/104, per PC)
        {34, 10, TriggerClass::Local}, // tr08 T10 (type 27): obj_move 112/37 (state flags 103/104, per PC)
        {8, 17, TriggerClass::Local}, // tr08 T17 (type 14): obj_move 112/37 (state flags 103, per PC)
        {21, 17, TriggerClass::Local}, // tr08 T17 (type 14): obj_move 112/37 (state flags 103, per PC)
        {34, 17, TriggerClass::Local}, // tr08 T17 (type 14): obj_move 112/37 (state flags 103, per PC)
    };

    // A trigger's class with no session config: the built-in table, else by its type and subject.
    inline TriggerClass BuiltInTriggerClass(uint16_t room, uint8_t index, uint8_t type, uint32_t subject)
    {
        for (const TriggerOverride& o : kBuiltInTriggerClasses)
            if (o.room == room && o.index == index)
                return o.cls;
        return ClassifyTrigger(type, subject);
    }

    struct TriggerConfig
    {
        Player self = Player::Host;
        uint32_t dedupeWindowMs = 1000; // the same (room, index) from both PCs within this: one run
        uint32_t maxFrameMs = 200;      // one frame counts at most this much of the window (TriggerAuthority::Clock)
        bool replayActions = true;       // false: Action triggers are never replayed (M15: not on a passive PC either)
        std::vector<TriggerOverride> overrides;
    };

    struct TriggerStats
    {
        uint32_t broadcast = 0;
        uint32_t suppressed = 0;
        uint32_t replayed = 0;
        uint32_t ignored = 0;
        uint32_t repeats = 0; // automatic re-runs within the dedupe window (run, not sent)
        uint32_t stalls = 0;  // frames longer than maxFrameMs (counted as maxFrameMs in the window)
    };

    class TriggerAuthority
    {
    public:
        explicit TriggerAuthority(TriggerConfig config = {}) : m_cfg(std::move(config)) {}

        Player Self() const { return m_cfg.self; }
        void SetConnected(bool connected)
        {
            if (m_connected && !connected)
                OnDisconnect();
            m_connected = connected;
        }
        bool Connected() const { return m_connected; }
        void SetRoom(Player p, uint16_t room) { m_rooms[static_cast<int>(p)] = room; }
        uint16_t RoomOf(Player p) const { return m_rooms[static_cast<int>(p)]; }
        Player Owner(uint16_t room) const { return RoomOwner(m_rooms, room); }
        // Passive (this PC's player spectates): only Local triggers and replays of the peer's run
        // here. The spectator's controlled unit is a copy of the other player's character, so its
        // zone and "controlled" conditions would fire the other player's triggers a second time.
        void SetPassive(bool passive) { m_passive = passive; }
        bool Passive() const { return m_passive; }
        // The other player spectates: its PC runs no RoomAuto trigger (above), so the rooms it
        // owns have theirs run here (sh1d T9, the Centurion dying in sh2a during split 5: the host
        // spectated and owned the room, and neither PC ran it).
        void SetPeerPassive(bool passive) { m_peerPassive = passive; }
        bool PeerPassive() const { return m_peerPassive; }

        TriggerClass Classify(uint16_t room, uint8_t index, uint8_t type, uint32_t subject) const
        {
            for (const TriggerOverride& o : m_cfg.overrides)
                if (o.room == room && o.index == index)
                    return o.cls;
            return BuiltInTriggerClass(room, index, type, subject);
        }


        // 0x57F800 hook, for a trigger that isn't running yet.
        TriggerDecision OnLocalTrigger(uint16_t room, uint8_t index, uint8_t type, uint32_t subject, uint32_t nowMs, Outbox& out)
        {
            nowMs = Clock(nowMs);
            if (m_armed && m_armedRoom == room && m_armedIndex == index)
            {
                m_armed = false;
                return TriggerDecision::RunLocal; // the replay we asked the glue for
            }
            if (!m_connected)
                return TriggerDecision::RunLocal;
            TriggerClass cls = Classify(room, index, type, subject);
            if (cls == TriggerClass::Local)
                return TriggerDecision::RunLocal;
            if (cls == TriggerClass::PartnerOnly)
            {
                m_stats.suppressed++;
                return TriggerDecision::Suppress;
            }
            if (m_passive)
            {
                m_stats.suppressed++;
                return TriggerDecision::Suppress;
            }
            Prune(nowMs);
            if (Recent(room, index, Source::Remote))
            {
                // The peer's run of it is (being) replayed here. A restart renews the record, as a
                // local repeat does: the streak stays the peer's, so a trigger whose condition still
                // holds after the replayed script ended isn't started again here as a run of this
                // PC's own once the window passes (tr06 T8, type 6 on camera cut 0).
                Renew(room, index, Source::Remote, nowMs);
                m_stats.suppressed++;
                return TriggerDecision::Suppress;
            }
            if (cls == TriggerClass::RoomAuto && Owner(room) != m_cfg.self && !m_peerPassive)
            {
                m_stats.suppressed++;
                return TriggerDecision::Suppress;
            }
            // An automatic trigger whose condition stays true restarts every frame once its script
            // ends (camera-cut zones, type 6; enemy checks, type 25; tr00 T3 after the brake split):
            // the peer hears of it once per streak. Each restart within the dedupe window renews the
            // record, so it is sent again only after the condition was false for a whole window.
            if (cls != TriggerClass::Action && Recent(room, index, Source::Local))
            {
                m_stats.repeats++;
                Renew(room, index, Source::Local, nowMs);
                return TriggerDecision::RunLocal;
            }
            Remember(room, index, Source::Local, nowMs);
            TriggerFired m;
            m.seq = ++m_sendSeq;
            m.room = room;
            m.index = index;
            m.type = type;
            m.who = m_cfg.self;
            m.cls = cls;
            m.subject = subject;
            Post(out, StoryMessage::TriggerFired, m);
            m_stats.broadcast++;
            return TriggerDecision::RunAndBroadcast;
        }

        // A TriggerFired from the peer. On Replay the glue calls 0x57F800(room, index, type) through
        // the hook (which then answers RunLocal once) and applies the rest of this frame's received
        // messages next frame, so the replayed script starts before the flag changes the peer's run
        // made (they follow on the ordered channel) and takes the same branches.
        RemoteTriggerResult OnRemoteTrigger(const TriggerFired& m, uint32_t nowMs)
        {
            nowMs = Clock(nowMs);
            if (!m_connected)
                return Ignore(RemoteTriggerResult::Disconnected);
            if (m_haveRecv && static_cast<int32_t>(m.seq - m_recvSeq) <= 0)
                return Ignore(RemoteTriggerResult::Duplicate);
            m_haveRecv = true;
            m_recvSeq = m.seq;
            if (RoomOf(m_cfg.self) != m.room)
                return Ignore(RemoteTriggerResult::NotInRoom);
            if (m.cls == TriggerClass::Action && !m_cfg.replayActions)
                return Ignore(RemoteTriggerResult::ActionNotReplayed);
            Prune(nowMs);
            if (Recent(m.room, m.index, Source::Local))
                return Ignore(RemoteTriggerResult::AlreadyRan);
            Remember(m.room, m.index, Source::Remote, nowMs);
            m_armed = true;
            m_armedAge = 0;
            m_armedRoom = m.room;
            m_armedIndex = m.index;
            m_stats.replayed++;
            return RemoteTriggerResult::Replay;
        }

        // True if this PC ran or replayed (room, index) within the dedupe window: its script may
        // still reach an event the peer announced.
        bool RanRecently(uint16_t room, uint8_t index, uint32_t nowMs)
        {
            nowMs = Clock(nowMs);
            Prune(nowMs);
            return Recent(room, index, Source::Local) || Recent(room, index, Source::Remote);
        }

        // The glue, every frame while a replay of (room, index) waits for its room (ReplayQueue) or
        // its replayed script runs: the peer's run stays recent here. Without it the record expired
        // after dedupeWindowMs while the replay waited out the guest's 8.3 s door, and the guest's
        // own scanner started tr06 T8 as a run of its own once the room was playable; and a replayed
        // script that ran longer than the window was followed by a "new" run of the trigger.
        void KeepReplay(uint16_t room, uint8_t index, uint32_t nowMs)
        {
            nowMs = Clock(nowMs);
            Prune(nowMs);
            if (Recent(room, index, Source::Remote))
                Renew(room, index, Source::Remote, nowMs);
            else
                Remember(room, index, Source::Remote, nowMs);
        }

        // The glue, every frame for each script thread that runs (room, index) here: its records
        // (this PC's run, or the peer's replayed here) stay recent while it runs, so a restart right
        // after a long run (the game restarts a type 6 trigger every frame while its camera cut is
        // active) is a repeat of that run, not a new one sent to the peer. tr06 T8 ran 9 s (Movie 2
        // held, played, end barrier); its restart when it ended went out as a second run.
        void KeepRunning(uint16_t room, uint8_t index, uint32_t nowMs)
        {
            nowMs = Clock(nowMs);
            Prune(nowMs);
            Renew(room, index, Source::Local, nowMs);
            Renew(room, index, Source::Remote, nowMs);
        }

        // The glue, every frame the room isn't in its Main phase (a cutscene, an event, a menu, a door: the game scans
        // the room's triggers from cRoomPhaseMain only, 0x6097E7 -> 0x57EA70): the dedupe window counts the frames a
        // trigger can restart in, so it holds still meanwhile. A type 6 trigger whose condition still held after an
        // unrelated cutscene longer than the window (tr06 T8 after Movie 8) was sent as a new run of this PC.
        void HoldWindow(uint32_t nowMs)
        {
            nowMs = Clock(nowMs);
            for (Record& r : m_recent)
                r.timeMs = nowMs;
        }

        // Every frame: an armed replay the glue didn't run through the hook (in the frame it was
        // returned, after this Update) expires at the next one.
        void Update(uint32_t nowMs)
        {
            nowMs = Clock(nowMs);
            if (m_armed && ++m_armedAge > 1)
                m_armed = false;
            Prune(nowMs);
        }

        void OnDisconnect()
        {
            m_recent.clear();
            m_armed = false;
            m_haveRecv = false;
            m_recvSeq = 0;
            m_sendSeq = 0;
        }

        // The peer's StorySync was made anew (StoryRestart): its TriggerFired seqs start at 1 again.
        void OnPeerRestart()
        {
            m_haveRecv = false;
            m_recvSeq = 0;
        }

        const TriggerStats& Stats() const { return m_stats; }

    private:
        enum class Source : uint8_t
        {
            Local,
            Remote,
        };
        struct Record
        {
            uint16_t room;
            uint8_t index;
            Source source;
            uint32_t timeMs;
        };

        RemoteTriggerResult Ignore(RemoteTriggerResult r)
        {
            m_stats.ignored++;
            return r;
        }
        // The window's clock: the wall clock, but one frame (the time between two calls) counts at most maxFrameMs. The
        // window stands for the frames a trigger can restart in; a frame the game thread stalled in (a load spike on a
        // busy PC, ~1.4-2.8 s on the shared test machine, 16 Dec 2026; a movie played to its end, 37 s without a late
        // frame) is one scan, not seconds without one. The record expired in that frame's Update, before the glue's
        // HoldWindow / KeepRunning (which only renew) could keep it: tr06 T8, replayed from the other player and then
        // restarted every frame on camera cut 0 (it exits on flag 73), or this PC's own run after Movie 2, was sent as
        // a new run of this PC after each such frame (S1.warp-trigger: T8 run 2; tr0b T10 twice the same way).
        uint32_t Clock(uint32_t wallMs)
        {
            if (!m_haveClock)
            {
                m_haveClock = true;
                m_wallMs = m_clockMs = wallMs;
                return m_clockMs;
            }
            uint32_t d = wallMs - m_wallMs;
            if (static_cast<int32_t>(d) <= 0)
                return m_clockMs; // the same frame (or an older time): no time passed
            m_wallMs = wallMs;
            if (d > m_cfg.maxFrameMs)
            {
                d = m_cfg.maxFrameMs;
                m_stats.stalls++;
            }
            m_clockMs += d;
            return m_clockMs;
        }
        void Prune(uint32_t nowMs)
        {
            std::erase_if(m_recent, [&](const Record& r) { return nowMs - r.timeMs >= m_cfg.dedupeWindowMs; });
        }
        bool Recent(uint16_t room, uint8_t index, Source s) const
        {
            return std::any_of(m_recent.begin(), m_recent.end(), [&](const Record& r) { return r.room == room && r.index == index && r.source == s; });
        }
        void Remember(uint16_t room, uint8_t index, Source s, uint32_t nowMs) { m_recent.push_back({room, index, s, nowMs}); }
        void Renew(uint16_t room, uint8_t index, Source s, uint32_t nowMs)
        {
            for (Record& r : m_recent)
                if (r.room == room && r.index == index && r.source == s)
                    r.timeMs = nowMs;
        }

        TriggerConfig m_cfg;
        bool m_haveClock = false;
        uint32_t m_wallMs = 0;  // the last wall time Clock saw
        uint32_t m_clockMs = 0; // the window's clock (Clock)
        bool m_connected = false;
        bool m_passive = false;
        bool m_peerPassive = false;
        uint16_t m_rooms[2] = {kNoRoom, kNoRoom};
        std::vector<Record> m_recent;
        bool m_armed = false;
        uint32_t m_armedAge = 0;
        uint16_t m_armedRoom = kNoRoom;
        uint8_t m_armedIndex = kNoTrigger;
        uint32_t m_sendSeq = 0;
        uint32_t m_recvSeq = 0;
        bool m_haveRecv = false;
        TriggerStats m_stats;
    };

    // ---- Replays waiting for their room -----------------------------------------------------------

    // A replay the authority accepted runs on a playable frame (room phase Main) in its room. The
    // TriggerFired can arrive while this PC is still in the door (or room) load into that room: the
    // player's room is the new one about 0.7 s into a door, and the door takes 8.3 s with its
    // animation, 1.4 s skipped (door_skip is per PC). So a replay waits for as long as this player
    // is in its room, playable or not (up to maxWaitMs), and is dropped only once the player has been
    // in another room for awayMs (it left, or never got there).
    struct ReplayQueueConfig
    {
        uint32_t awayMs = 5000;     // in another room this long: dropped
        uint32_t maxWaitMs = 60000; // a load that never ends (the game stuck): dropped
    };

    enum class ReplayDrop : uint8_t
    {
        Away,    // this player has been in another room for awayMs
        TooLong, // in the room, but it never became playable within maxWaitMs
    };

    struct ReadyReplay
    {
        TriggerFired m;
        uint32_t waitedMs = 0;
    };

    struct DroppedReplay
    {
        TriggerFired m;
        ReplayDrop why = ReplayDrop::Away;
        uint32_t waitedMs = 0;
    };

    class ReplayQueue
    {
    public:
        explicit ReplayQueue(ReplayQueueConfig config = {}) : m_cfg(config) {}

        void Push(const TriggerFired& m, uint32_t nowMs) { m_items.push_back({m, nowMs, nowMs}); }

        // Every frame, with this PC's room and whether it is playable (a playable frame, and the
        // trigger manager there). Elapsed times, so the 32-bit clock's wrap doesn't matter.
        void Update(uint16_t localRoom, bool playable, uint32_t nowMs, std::vector<ReadyReplay>& ready, std::vector<DroppedReplay>& dropped)
        {
            for (size_t i = 0; i < m_items.size();)
            {
                Item& it = m_items[i];
                uint32_t waited = nowMs - it.sinceMs;
                bool here = localRoom == it.m.room;
                if (here)
                    it.hereMs = nowMs;
                if (here && playable)
                    ready.push_back({it.m, waited});
                else if (here && waited > m_cfg.maxWaitMs)
                    dropped.push_back({it.m, ReplayDrop::TooLong, waited});
                else if (!here && nowMs - it.hereMs > m_cfg.awayMs)
                    dropped.push_back({it.m, ReplayDrop::Away, waited});
                else
                {
                    i++;
                    continue;
                }
                m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }

        // Each waiting replay (the glue keeps its record recent: TriggerAuthority::KeepReplay).
        template <class F>
        void ForEach(F&& f) const
        {
            for (const Item& it : m_items)
                f(it.m);
        }

        bool Empty() const { return m_items.empty(); }
        size_t Size() const { return m_items.size(); }
        void Clear() { m_items.clear(); }

    private:
        struct Item
        {
            TriggerFired m;
            uint32_t sinceMs;
            uint32_t hereMs; // the last frame this player was in the replay's room
        };
        ReplayQueueConfig m_cfg;
        std::vector<Item> m_items;
    };

    // ---- Event barrier (Plan task 32) -------------------------------------------------------------

    // Events both players see wherever they are (the table is TogetherEvents, after the split table's rooms).
    enum class TogetherEvent : uint8_t
    {
        No,
        Pull,  // the other player is pulled into the event's room for it
        Watch, // the other player watches it where it is (a direct playback in its own room)
    };
    inline TogetherEvent TogetherEventOf(uint16_t triggerRoom, uint8_t trigger);

    // Per kind: hold at the start, pull the other player in, wait for both at the end.
    struct KindPolicy
    {
        bool hold = false;
        bool pull = false;
        bool endBarrier = false;
    };
    inline KindPolicy PolicyOf(EventKind k)
    {
        switch (k)
        {
        case EventKind::Demo:
        case EventKind::Movie:
            return {true, true, true};
        case EventKind::AfterDemo:
            return {true, false, false}; // a sync point: both wait, released together, no end phase
        case EventKind::EventExec:
        default:
            return {}; // forks a script thread; replayed triggers already run it on both PCs
        }
    }

    // An event op reached by a local script.
    struct LocalOp
    {
        EventKind kind = EventKind::Demo;
        uint32_t id = 0;
        uint16_t room = kNoRoom;
        uint32_t scriptPos = 0;
        uint16_t triggerRoom = kNoRoom; // the trigger whose script this is, if the glue knows it
        uint8_t triggerIndex = kNoTrigger;
        uint8_t ordinal = 0;               // the event op's number in its trigger's run (1 = first; 0 unknown)
        float pos[3] = {}; // the local player's position (a pulled player arrives here)
        float yaw = 0;
    };

    enum class OpDecision : uint8_t
    {
        Run,    // call the original op
        Hold,   // return 0: the op runs again next frame
        SkipOp, // return 1 without the original: this PC already showed the event (direct playback)
    };

    struct BarrierConfig
    {
        Player self = Player::Host;
        uint32_t startTimeoutMs = 30000; // host: start without a guest that isn't ready by then
        uint32_t endTimeoutMs = 15000;   // host: continue without a guest that hasn't finished
        uint32_t skipTimeoutMs = 5000;   // host: a skip the host voted for passes after this (0: both must vote)
        uint32_t pullMemoryMs = 15000;   // a split pull (SubMove) into a room makes its events wait for that player this long
        uint32_t directGraceMs = 500;    // in the room, no local script at the op: ready to play directly
        uint32_t scriptGraceMs = 5000;   // ... when this PC ran / replayed the event's trigger
        uint32_t playedMemoryMs = 10000; // the same event's op reached again within this: SkipOp
        // Did this PC run or replay this trigger lately (its script may still reach the op)?
        std::function<bool(uint16_t room, uint8_t index)> ranTrigger;
    };

    enum class BarrierStage : uint8_t
    {
        Idle,
        WaitStart, // event known, waiting for both PCs to be ready
        Playing,   // released
        WaitEnd,   // this PC finished, waiting for the release of the end
    };

    struct BarrierStats
    {
        uint32_t events = 0;
        uint32_t startTimeouts = 0;
        uint32_t hostStartTimeouts = 0; // the host itself never got ready: the guest played alone (S2)
        uint32_t endTimeouts = 0;
        uint32_t skips = 0;
        uint32_t soloSkips = 0; // skips decided by the only player who watched the event
        uint32_t pulls = 0;
        uint32_t directPlays = 0;
        uint32_t cancels = 0;
    };

    // What the glue does with a barrier's output, in StoryApply.
    struct BarrierApply
    {
        std::vector<PullRequest> pulls;     // warp the local player into pull.room (sDoorLoad::request)
        std::vector<EventStart> playDirect; // released, and no local script is at the op: play it
        std::vector<EventRelease> releases; // what happened to the current event (held ops follow
                                            // OnLocalOp / OnLocalEnd; Skip: skip the demo / movie;
                                            // Cancel: free everything)
        std::vector<SkipVote> peerVotes;    // the other player voted (UI)
    };

    // Guest: the host's trigger runs in progress when it captured the record this PC loads
    // (RunsInProgress, story_format.h). The load starts those triggers again here; their event ops up
    // to the number the host's run had reached were shown already in this session, so they are
    // skipped. Kept from the message (it comes before the record, while no story session runs) until
    // the next record, the end of the session, a run's last shown event, or kMemoryMs.
    class ReloadedRuns
    {
    public:
        static constexpr uint32_t kMemoryMs = 60000;
        void Set(const RunsInProgress& m, uint32_t nowMs)
        {
            m_runs.clear();
            for (const auto& r : m.runs)
                if (r.events > 0)
                    m_runs.push_back(r);
            m_sinceMs = nowMs;
        }
        void Clear() { m_runs.clear(); }
        bool Empty() const { return m_runs.empty(); }

        // Where this PC's run goes on from: the host's thread's op (the run's ops in between are the ones
        // the host's run did before the record: its events, Demo_EntryPos putting the players at the start,
        // the timer), the run's event count there, and the pc of an event op there the host had counted
        // already (still to skip; -1 for none).
        struct Jump
        {
            uint32_t pc = kNoPc;
            uint8_t events = 0;
            int32_t countedAt = -1;
        };
        // This PC's run of (room, trigger), outside any subroutine (`depth` 0), reached its first event op
        // at `pc`: true and `out` if it can go on where the host's thread is (also outside a subroutine,
        // and further on). The run is forgotten unless an event op at that pc is still to skip.
        bool TakeJump(uint16_t room, uint8_t trigger, uint32_t pc, int32_t depth, uint32_t nowMs, Jump& out)
        {
            Expire(nowMs);
            for (size_t i = 0; i < m_runs.size(); i++)
            {
                const RunInProgress& r = m_runs[i];
                if (r.room != room || r.trigger != trigger)
                    continue;
                if (depth != 0 || r.pc == kNoPc || r.pc <= pc)
                    return false;
                out.pc = r.pc;
                out.events = r.events;
                out.countedAt = r.lastEventPc == r.pc ? static_cast<int32_t>(r.pc) : -1;
                if (out.countedAt < 0)
                    m_runs.erase(m_runs.begin() + static_cast<std::ptrdiff_t>(i));
                return true;
            }
            return false;
        }

        // This PC's run of (room, trigger) reached its event op number `ordinal` (1 = the first; 0 =
        // not known): true if the host's run had shown it.
        bool Skip(uint16_t room, uint8_t trigger, uint8_t ordinal, uint32_t nowMs)
        {
            Expire(nowMs);
            for (size_t i = 0; i < m_runs.size(); i++)
            {
                const RunInProgress& r = m_runs[i];
                if (r.room != room || r.trigger != trigger)
                    continue;
                if (ordinal == 0 || ordinal > r.events)
                    return false;
                if (ordinal == r.events)
                    m_runs.erase(m_runs.begin() + static_cast<std::ptrdiff_t>(i));
                return true;
            }
            return false;
        }

    private:
        void Expire(uint32_t nowMs)
        {
            if (!m_runs.empty() && nowMs - m_sinceMs > kMemoryMs)
                m_runs.clear();
        }
        std::vector<RunInProgress> m_runs;
        uint32_t m_sinceMs = 0;
    };

    // Review ST2 (16 Dec 2026): the script thread an event op was let run on (the barrier is Playing). The glue's end
    // check runs after the op handler; it missed the end when the game's event skip fast-forwarded the script, and when
    // the thread stopped (a room change, a game over), so the host's barrier stayed in Playing for good. Each frame the
    // glue reads the thread back: freed, running another script, or its pc off the op means the event is over on this
    // PC (OnLocalEnd), if the barrier is still on the same event (serial). The glue passes the thread's fields.
    struct EventEndWatch
    {
        const void* thread = nullptr;
        const void* script = nullptr;
        int32_t pc = -1;
        uint32_t serial = 0;

        void Start(const void* t, const void* s, int32_t at, uint32_t eventSerial) { *this = {t, s, at, eventSerial}; }
        void Clear() { *this = {}; }
        bool Watching() const { return thread != nullptr; }
        bool Ended(bool active, const void* s, int32_t at) const { return thread != nullptr && (!active || s != script || at != pc); }
    };

    class EventBarrier
    {
    public:
        explicit EventBarrier(BarrierConfig config = {}) : m_cfg(std::move(config)) {}

        Player Self() const { return m_cfg.self; }
        bool IsHost() const { return m_cfg.self == Player::Host; }
        void SetConnected(bool connected, BarrierApply& apply)
        {
            if (m_connected && !connected)
                OnDisconnect(apply);
            m_connected = connected;
        }
        bool Connected() const { return m_connected; }
        void SetRoom(Player p, uint16_t room, uint32_t nowMs)
        {
            int i = static_cast<int>(p);
            if (m_rooms[i] != room)
                m_roomSinceMs[i] = nowMs;
            m_rooms[i] = room;
        }
        uint16_t RoomOf(Player p) const { return m_rooms[static_cast<int>(p)]; }
        // Whether this PC's room is playable (a frame in room phase Main), every frame. Not during a
        // door or room load: the player's room is already the new one then (about 0.7 s into a
        // door), but nothing there can run yet. A PC becomes ready for a direct playback only once it
        // has been playable in the event's room for the grace (UpdateReady). Without it the guest,
        // still in its 8.3 s door into tr06, was marked ready 6 s after Movie 2 was announced; the
        // host started the movie alone, and the guest's replay of tr06 T8 never ran. Until the first
        // call the PC counts as playable (the tests that don't model loads).
        void SetLocalPlayable(bool playable, uint32_t nowMs)
        {
            if (playable && !m_localPlayable)
            {
                m_playableSinceMs = nowMs;
                m_hasPlayableSince = true;
            }
            m_localPlayable = playable;
        }
        bool LocalPlayable() const { return m_localPlayable; }
        // M15: a player in another room is pulled into an event's room (and waited for) only when the
        // event needs them there: they spectate (a spectator follows the other player anyway), or a
        // split op just pulled them into that room (SubMove: the script puts both characters there).
        // A playing player elsewhere is excused: the event plays without them, and they stay where
        // they are (tr11 T3's Movie 10 pulled a player from tr22 onto the cable's spot on the roof).
        void SetSpectating(Player p, bool spectating) { m_spectating[static_cast<int>(p)] = spectating; }
        bool Spectating(Player p) const { return m_spectating[static_cast<int>(p)]; }
        void NotePulled(Player p, uint16_t room, uint32_t nowMs)
        {
            m_pulled[static_cast<int>(p)] = {room, nowMs, true};
        }
        // The current event waits for this PC, which is in its room (or must come there) and isn't
        // ready: the glue closes this player's inventory, map or pause menu for it.
        bool AwaitsLocal() const
        {
            return m_ev.stage == BarrierStage::WaitStart && !m_ev.localReady && !m_ev.selfExcused &&
                   (RoomOf(m_cfg.self) == m_ev.start.room || NeedsIn(m_cfg.self, m_ev.start) || WatchedFromAfar(m_ev.start));
        }

        BarrierStage Stage() const { return m_ev.stage; }
        uint32_t Serial() const { return m_ev.start.serial; }
        const EventStart& Current() const { return m_ev.start; }
        bool Active() const { return m_ev.stage != BarrierStage::Idle; }
        // This PC plays the current event (it wasn't released without it).
        bool LocalPlays() const { return m_ev.stage == BarrierStage::Playing && !m_ev.missed; }
        bool Skipped() const { return m_ev.skipped; }
        bool Voted(Player p) const { return m_ev.votes[static_cast<int>(p)]; }
        // Whether `p` watches the current event: it plays it and hasn't finished it. A player who sits it
        // out (another room, not needed there) or was released without it doesn't take part in the skip
        // vote, nor one who finished first. The host knows both (the guest's ready, its done); the guest
        // reads the host's the way the host excuses itself: in another room the event doesn't need it in.
        bool Watches(Player p) const
        {
            if (m_ev.stage != BarrierStage::Playing && m_ev.stage != BarrierStage::WaitEnd)
                return false;
            if (p == m_cfg.self)
                return m_ev.stage == BarrierStage::Playing && !m_ev.missed;
            if (IsHost())
                return m_ev.peerPlays && !m_ev.peerDone;
            return RoomOf(p) == m_ev.start.room || NeedsIn(p, m_ev.start) || WatchedFromAfar(m_ev.start);
        }

        // True while the local player must stay paused: an event is waiting to start, or this PC
        // finished and waits for the other one. The glue returns 0 from the op handler while a
        // local script is held (OnLocalOp / OnLocalEnd say so too).
        // M15: not for an event this PC sits out (elsewhere and not needed there, or released without
        // it): that player plays on in its own room.
        bool ShouldHold() const
        {
            if (m_localPending.has)
                return true;
            if (m_ev.stage == BarrierStage::WaitStart)
                return !(RoomOf(m_cfg.self) != m_ev.start.room && !m_ev.localScript && !NeedsIn(m_cfg.self, m_ev.start) &&
                         !WatchedFromAfar(m_ev.start));
            if (m_ev.stage == BarrierStage::WaitEnd)
                return !m_ev.missed;
            return false;
        }

        // Demo_Start / PlayMovie (and AfterDemo sync points) entry, while the thread's step is 0.
        // Called every frame while held.
        OpDecision OnLocalOp(const LocalOp& op, uint32_t nowMs, Outbox& out)
        {
            m_nowMs = nowMs;
            KindPolicy pol = PolicyOf(op.kind);
            if (!m_connected || !pol.hold)
                return OpDecision::Run;
            if (m_ev.stage != BarrierStage::Idle && SameKey(m_ev.start, op))
            {
                switch (m_ev.stage)
                {
                case BarrierStage::WaitStart:
                    if (!m_ev.localScript)
                    {
                        m_ev.localScript = true;
                        if (m_ev.localReady && m_ev.localMode == ReadyMode::Direct)
                            m_ev.localMode = ReadyMode::Script; // not released yet: the script plays it
                    }
                    MarkLocalReady(ReadyMode::Script, out);
                    return OpDecision::Hold;
                case BarrierStage::Playing:
                    if (m_ev.localMode == ReadyMode::Script && !m_ev.localRan && !m_ev.missed)
                    {
                        m_ev.localRan = true;
                        return OpDecision::Run;
                    }
                    return OpDecision::SkipOp;
                default:
                    return OpDecision::SkipOp;
                }
            }
            if (WasPlayed(op, nowMs))
                return OpDecision::SkipOp;
            if (m_ev.stage != BarrierStage::Idle)
            {
                // Another event is on: hold, and come back when it's over.
                NoteLocalPending(op, out);
                return OpDecision::Hold;
            }
            if (IsHost())
            {
                m_localPending = {};
                EventStart ev = MakeStart(op, Player::Host, ++m_proposalSeq);
                BeginEvent(ev, true, nowMs, out);
                return m_ev.stage == BarrierStage::Idle ? OpDecision::Run : OpDecision::Hold;
            }
            NoteLocalPending(op, out);
            return OpDecision::Hold;
        }

        // The current event ended on this PC (the held op finished, or a direct playback ended).
        // Returns true while the local player must wait for the other PC (end barrier).
        bool OnLocalEnd(uint32_t nowMs, Outbox& out)
        {
            if (m_ev.stage == BarrierStage::Playing)
            {
                m_ev.stage = BarrierStage::WaitEnd;
                m_ev.localDoneMs = nowMs;
                m_ev.localDone = true;
                if (!PolicyOf(m_ev.start.kind).endBarrier)
                {
                    Finish(nowMs);
                    return false;
                }
                if (!IsHost())
                    Post(out, StoryMessage::EventDone, EventDone{m_ev.start.serial, Player::Guest, m_ev.skipped});
            }
            return m_ev.stage == BarrierStage::WaitEnd;
        }

        // The local player asks to skip (or withdraws).
        void VoteSkip(bool skip, uint32_t nowMs, Outbox& out)
        {
            if (m_ev.stage != BarrierStage::Playing && m_ev.stage != BarrierStage::WaitStart)
                return;
            int i = static_cast<int>(m_cfg.self);
            m_ev.votes[i] = skip;
            if (skip)
                m_ev.voteMs[i] = nowMs;
            Post(out, StoryMessage::SkipVote, SkipVote{m_ev.start.serial, m_cfg.self, skip});
        }

        // Every frame.
        void Update(uint32_t nowMs, Outbox& out, BarrierApply& apply)
        {
            m_nowMs = nowMs;
            if (!m_connected)
                return;
            if (m_ev.stage == BarrierStage::WaitStart)
                UpdateReady(nowMs, out);
            if (!IsHost())
                return;
            switch (m_ev.stage)
            {
            case BarrierStage::WaitStart:
            {
                bool guestOk = m_ev.peerReady || PeerExcused();
                bool timedOut = !guestOk && nowMs - m_ev.createdMs >= m_cfg.startTimeoutMs;
                if (m_ev.localReady && (guestOk || timedOut))
                {
                    if (timedOut)
                        m_stats.startTimeouts++;
                    Release(ReleasePhase::Start, timedOut, nowMs, out, apply);
                }
                else if (!m_ev.localReady && m_ev.peerReady && nowMs - m_ev.createdMs >= m_cfg.startTimeoutMs)
                {
                    // Review S2: the host never got ready (a spectating host whose pull never finished):
                    // the guest, held at the op, plays it alone; the host misses it (ApplyRelease) and
                    // its script skips the op if it gets there later.
                    m_stats.hostStartTimeouts++;
                    Release(ReleasePhase::Start, false, nowMs, out, apply);
                }
                break;
            }
            case BarrierStage::Playing:
            case BarrierStage::WaitEnd:
            {
                // The vote is among the players who watch the event (Watches): one watching alone skips
                // with its own Esc. Before, the host only looked at votes while it played the event
                // itself, so a guest alone in a cutscene (tr0b's Demo 4 and Movie 11, the host in tr11)
                // voted and nothing happened; and a lone host waited the 5 s.
                if (!m_ev.skipped)
                {
                    bool hostWatches = Watches(Player::Host), guestWatches = Watches(Player::Guest);
                    bool all = (hostWatches || guestWatches) && (!hostWatches || m_ev.votes[0]) && (!guestWatches || m_ev.votes[1]);
                    bool hostDecides = hostWatches && m_cfg.skipTimeoutMs != 0 && m_ev.votes[0] && nowMs - m_ev.voteMs[0] >= m_cfg.skipTimeoutMs;
                    if (all || hostDecides)
                    {
                        m_stats.skips++;
                        if (!hostWatches || !guestWatches)
                            m_stats.soloSkips++;
                        Release(ReleasePhase::Skip, false, nowMs, out, apply);
                        m_ev.skipped = true; // also when the host isn't playing it (its ApplyRelease ignores the skip)
                        break;
                    }
                }
                if (m_ev.stage == BarrierStage::WaitEnd)
                {
                    bool guestOk = m_ev.peerDone || m_ev.peerMissed || PeerExcused();
                    bool timedOut = !guestOk && nowMs - m_ev.localDoneMs >= m_cfg.endTimeoutMs;
                    if (guestOk || timedOut)
                    {
                        if (timedOut)
                            m_stats.endTimeouts++;
                        Release(ReleasePhase::End, timedOut, nowMs, out, apply);
                    }
                }
                break;
            }
            default:
                if (m_pendingProposal.has)
                {
                    EventStart ev = m_pendingProposal.start;
                    m_pendingProposal = {};
                    BeginEvent(ev, false, nowMs, out);
                }
                break;
            }
        }

        // Messages (story ids EventStart..EventRelease).
        void OnMessage(uint16_t type, const uint8_t* data, size_t size, uint32_t nowMs, Outbox& out, BarrierApply& apply)
        {
            m_nowMs = nowMs;
            if (!m_connected)
                return;
            switch (static_cast<StoryMessage>(type))
            {
            case StoryMessage::EventStart:
            {
                EventStart m;
                if (!Decode(data, size, m))
                    return;
                if (IsHost())
                {
                    if (m.serial != 0 || m.proposer != Player::Guest)
                        return;
                    if (m_ev.stage != BarrierStage::Idle)
                    {
                        if (SameKey(m_ev.start, m))
                        {
                            // Both scripts reached the same op: the guest's proposal is this event.
                            if (m_ev.start.proposer == Player::Host)
                                m_ev.peerProposal = m.proposal;
                            return;
                        }
                        m_pendingProposal = {true, m};
                        return;
                    }
                    BeginEvent(m, false, nowMs, out);
                }
                else
                {
                    if (m.serial == 0 || (m_ev.stage != BarrierStage::Idle && m.serial == m_ev.start.serial))
                        return;
                    if (m_ev.stage != BarrierStage::Idle)
                        Cancel(apply); // superseded (the host never sends a new event before ending one)
                    m_ev = {};
                    m_ev.stage = BarrierStage::WaitStart;
                    m_ev.start = m;
                    m_ev.createdMs = nowMs;
                    m_stats.events++;
                    bool mine = m_localPending.has && SameKey(m_localPending.start, m);
                    if (mine)
                    {
                        m_ev.localScript = true;
                        m_localPending = {};
                    }
                    m_ev.expectScript = mine || ExpectScript(m);
                    if (m_ev.localScript)
                        MarkLocalReady(ReadyMode::Script, out);
                }
                break;
            }
            case StoryMessage::EventReady:
            {
                EventReady m;
                if (!IsHost() || !Decode(data, size, m) || m.serial != m_ev.start.serial || m_ev.stage == BarrierStage::Idle)
                    return;
                m_ev.peerReady = true;
                break;
            }
            case StoryMessage::EventDone:
            {
                EventDone m;
                if (!IsHost() || !Decode(data, size, m) || m.serial != m_ev.start.serial || m_ev.stage == BarrierStage::Idle)
                    return;
                m_ev.peerDone = true;
                break;
            }
            case StoryMessage::SkipVote:
            {
                SkipVote m;
                if (!Decode(data, size, m) || m.serial != m_ev.start.serial || m_ev.stage == BarrierStage::Idle || m.who == m_cfg.self)
                    return;
                int i = static_cast<int>(m.who);
                m_ev.votes[i] = m.skip;
                if (m.skip)
                    m_ev.voteMs[i] = nowMs;
                apply.peerVotes.push_back(m);
                break;
            }
            case StoryMessage::PullRequest:
            {
                PullRequest m;
                if (IsHost() || !Decode(data, size, m))
                    return;
                if (m_ev.stage == BarrierStage::Idle || m.serial != m_ev.start.serial)
                    return; // a pull for an event that is already over
                m_stats.pulls++;
                apply.pulls.push_back(m);
                break;
            }
            case StoryMessage::EventRelease:
            {
                EventRelease m;
                if (IsHost() || !Decode(data, size, m) || m.serial != m_ev.start.serial || m_ev.stage == BarrierStage::Idle)
                    return;
                ApplyRelease(m, nowMs, out, apply);
                break;
            }
            default:
                break;
            }
        }

        // Connection lost: free every hold, as single-player.
        void OnDisconnect(BarrierApply& apply)
        {
            if (m_ev.stage != BarrierStage::Idle || m_localPending.has)
                Cancel(apply);
            m_ev = {};
            m_localPending = {};
            m_pendingProposal = {};
            m_played.clear();
            m_pulled[0] = m_pulled[1] = {};
            m_serialSeq = 0;
            m_proposalSeq = 0;
        }

        const BarrierStats& Stats() const { return m_stats; }

    private:
        struct Event
        {
            BarrierStage stage = BarrierStage::Idle;
            EventStart start;
            uint32_t createdMs = 0;
            bool localScript = false; // a local script is held at the op
            bool expectScript = false;
            bool localReady = false;
            ReadyMode localMode = ReadyMode::Script;
            bool localRan = false; // the held op was let run
            bool localDone = false;
            uint32_t localDoneMs = 0;
            bool peerReady = false; // host only
            bool peerDone = false;  // host only
            bool peerPlays = false; // host only: the guest was ready at the start's release (it plays the event)
            bool peerMissed = false;
            bool missed = false; // released before this PC was ready: it doesn't play the event
            bool selfExcused = false;
            bool skipped = false;
            bool votes[2] = {};
            uint32_t voteMs[2] = {};
            uint32_t peerProposal = 0;
        };
        struct Pending
        {
            bool has = false;
            EventStart start;
        };
        struct Played
        {
            EventKind kind;
            uint32_t id;
            uint16_t room;
            uint32_t scriptPos;
            uint16_t triggerRoom;
            uint8_t triggerIndex;
            uint8_t ordinal;
            uint32_t timeMs;
        };

        // The same event on both PCs: the same op (id and script position), or, in a trigger's
        // script, the same trigger and the same event op number in its run. A script that branches
        // by character (PlayerCheck) reaches another op on each PC; each PC plays its own.
        template <class A, class B>
        static bool SameKey(const A& a, const B& b)
        {
            if (a.kind != b.kind || a.room != b.room)
                return false;
            if (a.ordinal != 0 && b.ordinal != 0 && a.triggerIndex != kNoTrigger && a.triggerRoom == b.triggerRoom &&
                a.triggerIndex == b.triggerIndex)
                return a.ordinal == b.ordinal;
            return a.id == b.id && a.scriptPos == b.scriptPos;
        }

        EventStart MakeStart(const LocalOp& op, Player proposer, uint32_t proposal) const
        {
            EventStart ev;
            ev.proposal = proposal;
            ev.kind = op.kind;
            ev.proposer = proposer;
            ev.room = op.room;
            ev.id = op.id;
            ev.scriptPos = op.scriptPos;
            ev.triggerRoom = op.triggerRoom;
            ev.triggerIndex = op.triggerIndex;
            ev.ordinal = op.ordinal;
            for (int i = 0; i < 3; i++)
                ev.pos[i] = op.pos[i];
            ev.yaw = op.yaw;
            return ev;
        }

        bool ExpectScript(const EventStart& ev) const
        {
            return ev.triggerRoom != kNoRoom && m_cfg.ranTrigger && m_cfg.ranTrigger(ev.triggerRoom, ev.triggerIndex);
        }

        void NoteLocalPending(const LocalOp& op, Outbox& out)
        {
            if (m_localPending.has && SameKey(m_localPending.start, op))
                return;
            m_localPending = {true, MakeStart(op, m_cfg.self, ++m_proposalSeq)};
            if (!IsHost())
                Post(out, StoryMessage::EventStart, m_localPending.start);
        }

        // An event of `ev`'s kind wants `p` in its room (see SetSpectating): the kind pulls, and p
        // spectates or was just pulled there by a split op.
        bool NeedsIn(Player p, const EventStart& ev) const
        {
            if (!PolicyOf(ev.kind).pull)
                return false;
            if (TogetherEventOf(ev.triggerRoom, ev.triggerIndex) == TogetherEvent::Pull)
                return true; // the story both see (the train crash): pulled in wherever it is
            int i = static_cast<int>(p);
            if (m_spectating[i])
                return true;
            const PulledInto& q = m_pulled[i];
            return q.valid && q.room == ev.room && m_nowMs - q.ms < m_cfg.pullMemoryMs;
        }

        // A Watch event (TogetherEventOf): a player in another room plays it directly where it is, and is waited for
        // like one in the room (not excused, not pulled).
        static bool WatchedFromAfar(const EventStart& ev)
        {
            return PolicyOf(ev.kind).pull && TogetherEventOf(ev.triggerRoom, ev.triggerIndex) == TogetherEvent::Watch;
        }

        // Host: the other player is excused when it doesn't need to be there (elsewhere, and the
        // event doesn't need it: NeedsIn) or its own script is held at another event in another room.
        bool PeerExcused() const
        {
            Player peer = Other(m_cfg.self);
            bool elsewhere = RoomOf(peer) != m_ev.start.room;
            if (elsewhere && !NeedsIn(peer, m_ev.start) && !WatchedFromAfar(m_ev.start))
                return true;
            return elsewhere && m_pendingProposal.has && m_pendingProposal.start.room != m_ev.start.room;
        }
        bool SelfExcused() const
        {
            return RoomOf(m_cfg.self) != m_ev.start.room &&
                   ((!NeedsIn(m_cfg.self, m_ev.start) && !WatchedFromAfar(m_ev.start)) ||
                    (m_localPending.has && m_localPending.start.room != m_ev.start.room));
        }

        // Host: create the event (host's own op, or a guest proposal) and announce it.
        void BeginEvent(EventStart ev, bool hostScript, uint32_t nowMs, Outbox& out)
        {
            ev.serial = ++m_serialSeq;
            m_ev = {};
            m_ev.stage = BarrierStage::WaitStart;
            m_ev.start = ev;
            m_ev.createdMs = nowMs;
            m_ev.localScript = hostScript;
            m_ev.expectScript = hostScript || ExpectScript(ev);
            m_stats.events++;
            if (hostScript)
                m_localPending = {};
            Post(out, StoryMessage::EventStart, ev);
            KindPolicy pol = PolicyOf(ev.kind);
            if (pol.pull && RoomOf(Player::Guest) != ev.room && !PeerExcused() && !WatchedFromAfar(ev))
            {
                m_stats.pulls++;
                Post(out, StoryMessage::PullRequest, PullFor(ev));
            }
            if (pol.pull && RoomOf(Player::Host) != ev.room && !SelfExcused() && !WatchedFromAfar(ev))
            {
                m_stats.pulls++;
                m_selfPulls.push_back(PullFor(ev));
            }
            if (hostScript)
                MarkLocalReady(ReadyMode::Script, out);
        }

        static PullRequest PullFor(const EventStart& ev)
        {
            PullRequest p;
            p.serial = ev.serial;
            p.room = ev.room;
            p.reason = PullReason::Event;
            for (int i = 0; i < 3; i++)
                p.pos[i] = ev.pos[i];
            p.yaw = ev.yaw;
            return p;
        }

        void MarkLocalReady(ReadyMode mode, Outbox& out)
        {
            if (m_ev.localReady)
                return;
            m_ev.localReady = true;
            m_ev.localMode = mode;
            if (!IsHost())
                Post(out, StoryMessage::EventReady, EventReady{m_ev.start.serial, Player::Guest, mode, RoomOf(m_cfg.self)});
        }

        void UpdateReady(uint32_t nowMs, Outbox& out)
        {
            if (m_ev.localReady)
                return;
            if (m_ev.localScript)
            {
                MarkLocalReady(ReadyMode::Script, out);
                return;
            }
            if (SelfExcused() && IsHost())
            {
                // The host's own script is held at another event elsewhere: it sits this one out
                // rather than block its release.
                m_ev.selfExcused = true;
                MarkLocalReady(ReadyMode::Direct, out);
                return;
            }
            int i = static_cast<int>(m_cfg.self);
            // A Watch event (TogetherEventOf) is played directly where this player is: no room to be in.
            if ((RoomOf(m_cfg.self) != m_ev.start.room && !WatchedFromAfar(m_ev.start)) || !m_localPlayable)
                return;
            // In the room, playable there and the event known, all for `grace`: elapsed times, which
            // survive the 32-bit clock's wrap (review S11: the later of two timestamps by max() doesn't).
            uint32_t elapsed = std::min(nowMs - m_roomSinceMs[i], nowMs - m_ev.createdMs);
            if (m_hasPlayableSince)
                elapsed = std::min(elapsed, nowMs - m_playableSinceMs);
            uint32_t grace = m_ev.expectScript ? m_cfg.scriptGraceMs : m_cfg.directGraceMs;
            if (elapsed >= grace)
                MarkLocalReady(ReadyMode::Direct, out);
        }

        // Host: release a phase on both PCs.
        void Release(ReleasePhase phase, bool timedOut, uint32_t nowMs, Outbox& out, BarrierApply& apply)
        {
            EventRelease r{m_ev.start.serial, phase, timedOut};
            if (phase == ReleasePhase::Start && timedOut)
                m_ev.peerMissed = true;
            if (phase == ReleasePhase::Start)
                m_ev.peerPlays = m_ev.peerReady && !timedOut; // the guest's ApplyRelease: missed unless ready
            Post(out, StoryMessage::EventRelease, r);
            ApplyRelease(r, nowMs, out, apply);
        }

        // Both PCs: what a release means locally.
        void ApplyRelease(const EventRelease& r, uint32_t nowMs, Outbox& out, BarrierApply& apply)
        {
            switch (r.phase)
            {
            case ReleasePhase::Start:
                if (m_ev.stage != BarrierStage::WaitStart)
                    return;
                m_ev.stage = BarrierStage::Playing;
                if (!m_ev.localReady || m_ev.selfExcused)
                {
                    // Released without this PC (start timeout, or excused): it doesn't play it.
                    m_ev.missed = true;
                    apply.releases.push_back(r);
                    Remember(m_ev.start, nowMs);
                    if (!IsHost())
                        Post(out, StoryMessage::EventDone, EventDone{m_ev.start.serial, Player::Guest, true});
                    m_ev.stage = BarrierStage::WaitEnd;
                    m_ev.localDone = true;
                    m_ev.localDoneMs = nowMs;
                    return;
                }
                apply.releases.push_back(r);
                if (m_ev.localMode == ReadyMode::Direct)
                {
                    m_stats.directPlays++;
                    apply.playDirect.push_back(m_ev.start);
                    Remember(m_ev.start, nowMs); // the local script reaching the op later: SkipOp
                }
                break;
            case ReleasePhase::Skip:
                if (m_ev.stage != BarrierStage::Playing)
                    return;
                m_ev.skipped = true;
                apply.releases.push_back(r);
                break;
            case ReleasePhase::End:
                apply.releases.push_back(r);
                Finish(nowMs);
                break;
            case ReleasePhase::Cancel:
                apply.releases.push_back(r);
                Remember(m_ev.start, nowMs);
                m_ev = {};
                break;
            }
        }

        void Finish(uint32_t nowMs)
        {
            Remember(m_ev.start, nowMs);
            m_ev = {};
        }

        void Cancel(BarrierApply& apply)
        {
            m_stats.cancels++;
            apply.releases.push_back(EventRelease{m_ev.start.serial, ReleasePhase::Cancel, false});
        }

        void Remember(const EventStart& ev, uint32_t nowMs)
        {
            m_played.push_back({ev.kind, ev.id, ev.room, ev.scriptPos, ev.triggerRoom, ev.triggerIndex, ev.ordinal, nowMs});
            if (m_played.size() > 16)
                m_played.erase(m_played.begin());
        }
        bool WasPlayed(const LocalOp& op, uint32_t nowMs)
        {
            std::erase_if(m_played, [&](const Played& p) { return nowMs - p.timeMs >= m_cfg.playedMemoryMs; });
            return std::any_of(m_played.begin(), m_played.end(), [&](const Played& p) { return SameKey(p, op); });
        }

    public:
        // Host: pulls of the host's own player (the event's room is elsewhere). Taken once.
        std::vector<PullRequest> TakeSelfPulls()
        {
            std::vector<PullRequest> v;
            v.swap(m_selfPulls);
            return v;
        }

    private:
        struct PulledInto
        {
            uint16_t room = kNoRoom;
            uint32_t ms = 0;
            bool valid = false;
        };
        BarrierConfig m_cfg;
        bool m_connected = false;
        uint32_t m_nowMs = 0;
        bool m_spectating[2] = {};
        PulledInto m_pulled[2];
        uint16_t m_rooms[2] = {kNoRoom, kNoRoom};
        uint32_t m_roomSinceMs[2] = {};
        bool m_localPlayable = true;
        bool m_hasPlayableSince = false;
        uint32_t m_playableSinceMs = 0;
        Event m_ev;
        Pending m_localPending;    // a local op waiting (guest: proposed; host: busy)
        Pending m_pendingProposal; // host: a guest proposal waiting for the current event to end
        std::vector<Played> m_played;
        std::vector<PullRequest> m_selfPulls;
        uint32_t m_serialSeq = 0;
        uint32_t m_proposalSeq = 0;
        BarrierStats m_stats;
    };

    // ---- Split policy (Plan tasks 33-35) ----------------------------------------------------------

    // One row of the co-op split table: when `op` runs in `room` (trigger `trigger`, kNoTrigger: any)
    // the glue does `action` instead, and the characters' roles become `rebecca` / `billy`. If
    // `roleFlag` is set (not 0xFFFF) and that story flag is 1, the two roles are swapped (the train
    // brake: Flag 109 says who stays). `forced`: the character a CharChange2 forces (the script's
    // character-specific part runs on that character's PC only; the other PC ends the script).
    struct SplitRule
    {
        SplitId split = SplitId::None;
        SplitOp op = SplitOp::None;
        uint16_t room = kNoRoom; // kNoRoom: any room (generic fallback)
        uint8_t trigger = kNoTrigger;
        CoopAction action = CoopAction::RunAsIs;
        uint8_t forced = 0; // 0 none, kRebecca, kBilly
        Role rebecca = Role::Unchanged;
        Role billy = Role::Unchanged;
        uint16_t roleFlag = 0xFFFF;
        SplitId endsAt = SplitId::None;
        const char* what = "";
        uint16_t pullUnlessFlag = 0xFFFF; // GatherHere: no pull while this story flag is 1
    };

    // Room indices (Room-IDs).
    namespace rooms
    {
        inline constexpr uint16_t tr00 = 0, tr01 = 1, tr02 = 2, tr06 = 6, tr07 = 7, tr0a = 10, tr0e = 14, tr0f = 15, tr11 = 17;
        inline constexpr uint16_t sh00 = 36, sh0b = 47, sh0e = 50, sh1a = 62, sh1d = 65, sh1e = 66, sh1f = 67;
        inline constexpr uint16_t dm02 = 88, dm05 = 91, dm0a = 96, dm0b = 97;
        inline constexpr uint16_t ch00 = 99, ch01 = 100, ch03 = 102, ch0d = 112;
        inline constexpr uint16_t bt02 = 134;
        inline constexpr uint16_t pl01 = 142, pl0b = 152, pl0c = 153, pl0f = 156, pl13 = 160, pl14 = 161, pl17 = 164, pl18 = 165, pl20 = 173,
                                  pl21 = 174;
    }

    // ---- Doors both players go through together (16 Dec 2026 session, items 10 and 14; 17 Dec: RE5's doors) --
    //
    // Story doors whose script brings the AI partner along in single-player (SubMove, TraceOn or TraceCheck
    // before the `door` op) into a room whose story needs both characters there: a first-entry cutscene with
    // both (sh1e T6 Demo 30, sh00 T14 Movie 13, pl17 T11 Movie 33, pl18 T2 Movie 34), or a check that waits
    // for the partner (tr00 T3's SubAreaCheck after tr01 T1's fade to black: alone there, the screen stayed
    // black and the controls paused for good, the 16 Dec softlock). In co-op the door takes both players: the
    // run that reaches the door op pulls the other player through the same door into the same room
    // (PullRequest, reason Split, with the door's entry), and that room's events wait for it
    // (EventBarrier::NotePulled).
    // Ted, 17 Dec 2026: "like RE5: one player actions the door, it then goes into a waiting-for-the-other-player
    // state. They can cancel out of it, or wait for the other player to also action the door. When both players
    // action the door, it then takes you to the next room." The gate opens once both players actioned the door
    // (DoorHandshake: the first one is ready there, held still, "Waiting for <name>", and can cancel; the other
    // sees "<name> is waiting for you"), or with the other one already in the door's room. No "too dangerous to
    // go alone", no going through alone, no pull because the other one came close.
    //   Check: the script's own partner check (SubAreaCheck / TraceCheck, whose 0 shows "It's too dangerous to
    //          go alone.") holds at the op while this player is ready, after the script's own lock checks and
    //          choices (tr02 T1's key card, sh1f T4's ladder); it goes on with 1 once both are ready. A cancel
    //          ends the script copy there (no message).
    //   Start: the script pauses or fades before any check (tr01 T1, pl21 T2): the trigger doesn't start while
    //          this player is ready; it starts once both are.
    // Only the host's run goes through (the host decides the go); the guest's held copy ends and the host's door
    // pulls it through.
    // Found with tools/coop/trigger-audit dump (every trigger with `door` and a partner op); the doors left
    // out keep their single-player meaning with a player as the partner: dm0b T5 and ch03 T2 (only Rebecca
    // goes on), dm0a T4 and sh12 T4 (NotFollowing), pl0b T3 / pl13 T4 (lifts: the operator stays) and
    // pl17 T4-T7 (out of pl17 after the Queen Leech: no event in pl20 needs both).
    enum class TogetherGate : uint8_t
    {
        None,  // the door takes both; no gate (tr00 T2: the runner can't walk to sh1e, the crash puts it there)
        Check, // the script's partner check holds while this player is ready (BothReady)
        Start, // the trigger starts only once both players are ready
    };
    struct TogetherDoor
    {
        uint16_t room;
        uint8_t trigger;
        uint16_t toRoom; // the door op's target (base room) and entry
        uint8_t toEntry;
        uint8_t model; // the door op's animation (the pulled player goes through the same door)
        uint8_t direction;
        TogetherGate gate;
        const char* what;
    };

    inline std::span<const TogetherDoor> TogetherDoors()
    {
        namespace r = rooms;
        using G = TogetherGate;
        static const TogetherDoor table[] = {
            {r::tr02, 1, r::tr01, 1, 7, 1, G::Check, "the key card door (after Movie 6): into tr01, which can't be left backwards before the brake"},
            {r::tr01, 1, r::tr00, 0, 1, 1, G::Start, "into tr00: its T3 waits for the partner behind tr01 T1's fade to black (Demo 29, the brake)"},
            {r::tr00, 2, r::sh1e, 0, 0, 0, G::None, "after the train crash (Movie 7): sh1e T6's Demo 30 with both"},
            {r::sh1f, 4, r::sh00, 3, 89, 0, G::Check, "into the Main Hall (after the ladder's choice): sh00 T14's Movie 13 with both"},
            {r::pl21, 2, r::pl17, 0, 121, 0, G::Start, "into the Queen Leech's room (it fades out first): pl17 T11's Movie 33 with both"},
            {r::pl20, 4, r::pl18, 0, 0, 0, G::Check, "the lift to the second Queen Leech (after Demo 123): pl18 T2's Movie 34 with both"},
        };
        return table;
    }

    inline const TogetherDoor* FindTogetherDoor(uint16_t room, uint8_t trigger)
    {
        for (const TogetherDoor& d : TogetherDoors())
            if (d.room == room && d.trigger == trigger)
                return &d;
        return nullptr;
    }

    // The door a pull into (room, entry) is for, if it is a together door (the pulled PC takes its animation).
    inline const TogetherDoor* FindTogetherDoorTo(uint16_t toRoom, uint8_t toEntry)
    {
        for (const TogetherDoor& d : TogetherDoors())
            if (d.toRoom == toRoom && d.toEntry == toEntry)
                return &d;
        return nullptr;
    }
    // What DoorHandshake tells the glue to do now.
    enum class DoorStep : uint8_t
    {
        None,
        Go,      // host: both actioned the door; this PC's run goes through it now (pulling the guest with it)
        Through, // guest: the host takes this player through the door; its own copy of the script ends, the pull comes
    };

    // Ted, 17 Dec 2026 (TogetherDoors): a together door goes once both players actioned it. Each PC tells the other
    // when its player is ready at a door (actioned it, held there) and when it cancels. The host decides: both ready
    // at the same door, it sends Go and waits; the guest answers GoAck if it is still ready (from then on it can't
    // cancel; its copy of the script ends and the host's door pulls it through) or Cancel (it cancelled meanwhile:
    // the host stays ready, now the one waiting). Both actioning it in the same frame is the same as one after the
    // other. A disconnect ends both sides.
    class DoorHandshake
    {
    public:
        struct Side
        {
            bool on = false;
            uint16_t room = kNoRoom;
            uint8_t trigger = kNoTrigger;
            uint32_t sinceMs = 0;
            bool At(uint16_t r, uint8_t t) const { return on && room == r && trigger == t; }
        };

        explicit DoorHandshake(Player self = Player::Host) : m_self(self) {}

        void SetConnected(bool c)
        {
            m_connected = c;
            if (!c)
            {
                m_local = {};
                m_remote = {};
                m_going = {};
            }
        }
        bool Connected() const { return m_connected; }

        // This player is ready at a door (actioned it); the other player's ready door.
        const Side& Local() const { return m_local; }
        const Side& Remote() const { return m_remote; }
        // A go is under way at this door (the host waits for the guest's GoAck; the guest waits for the pull):
        // the ready player can't cancel.
        bool Going() const { return m_going.on; }
        const Side& GoingAt() const { return m_going; }

        // This player actioned the together door (room, trigger) and its gate is shut: it is ready there (again: no
        // new message). Host: with the other player ready at the same door, the go starts (Go sent).
        void OnLocalAction(uint16_t room, uint8_t trigger, uint32_t nowMs, Outbox& out)
        {
            if (!m_connected || m_going.on)
                return;
            if (!m_local.At(room, trigger))
            {
                m_local = {true, room, trigger, nowMs};
                Post(out, StoryMessage::DoorReady, DoorReady{room, trigger, DoorSignal::Ready, 0});
            }
            Decide(nowMs, out);
        }

        // This player isn't ready any more (cancelled, left the room, an event, its script stopped). False while a
        // go is under way (it goes through).
        bool Cancel(Outbox& out)
        {
            if (!m_local.on || m_going.on)
                return false;
            if (m_connected)
                Post(out, StoryMessage::DoorReady, DoorReady{m_local.room, m_local.trigger, DoorSignal::Cancel, 0});
            m_local = {};
            return true;
        }

        DoorStep OnRemote(const DoorReady& m, uint32_t nowMs, Outbox& out)
        {
            if (!m_connected)
                return DoorStep::None;
            switch (m.signal)
            {
            case DoorSignal::Ready:
                m_remote = {true, m.room, m.trigger, nowMs};
                Decide(nowMs, out);
                return DoorStep::None;
            case DoorSignal::Cancel:
                if (m_remote.At(m.room, m.trigger))
                    m_remote = {};
                // The guest wasn't ready any more when the host's Go came: the host stays ready and waits.
                if (m_self == Player::Host && m_going.At(m.room, m.trigger))
                    m_going = {};
                return DoorStep::None;
            case DoorSignal::Go:
                if (m_self != Player::Guest)
                    return DoorStep::None;
                if (m_local.At(m.room, m.trigger))
                {
                    Post(out, StoryMessage::DoorReady, DoorReady{m.room, m.trigger, DoorSignal::GoAck, m.serial});
                    m_going = {true, m.room, m.trigger, nowMs};
                    m_local = {};
                    m_remote = {};
                    return DoorStep::Through;
                }
                // Not ready at that door (any more): the host waits on.
                Post(out, StoryMessage::DoorReady, DoorReady{m.room, m.trigger, DoorSignal::Cancel, 0});
                return DoorStep::None;
            case DoorSignal::GoAck:
                if (m_self != Player::Host || !m_going.At(m.room, m.trigger) || m.serial != m_goSerial)
                    return DoorStep::None;
                m_going = {};
                m_local = {};
                m_remote = {};
                return DoorStep::Go;
            }
            return DoorStep::None;
        }

        // The guest's go is over (the pull came, it left the room) or timed out; the host's Go got no answer in time.
        void EndGoing() { m_going = {}; }
        void Update(uint32_t nowMs)
        {
            if (m_going.on && nowMs - m_going.sinceMs > kGoTimeoutMs)
                m_going = {};
        }

        static constexpr uint32_t kGoTimeoutMs = 5000;

    private:
        void Decide(uint32_t nowMs, Outbox& out)
        {
            if (m_self != Player::Host || m_going.on || !m_local.on || !m_remote.At(m_local.room, m_local.trigger))
                return;
            m_going = {true, m_local.room, m_local.trigger, nowMs};
            Post(out, StoryMessage::DoorReady, DoorReady{m_local.room, m_local.trigger, DoorSignal::Go, ++m_goSerial});
        }

        Player m_self;
        bool m_connected = false;
        Side m_local;
        Side m_remote;
        Side m_going;
        uint16_t m_goSerial = 0;
    };

    // ---- Events both players see (16 Dec 2026 session, items 12 and 21) ----------------------------------
    //
    // M15 excuses a playing player in another room from an event (it plays on where it is). These triggers'
    // events are the story both players must see:
    //   Pull:  the other player is pulled into the event's room for it (as a spectator is). tr00 T2: the train
    //          crash (Demo 20 / 19, then Movie 7) runs on the PC at the brake; the runner, back in tr0a or on
    //          the way, missed both and was pulled into tr00 only after them, by the SubMove before the door,
    //          when the presser was already on its way to sh1e.
    //   Watch: the other player watches it where it is, without moving (a direct playback in its own room).
    //          dm02 T5: Rebecca's fall (Movie 17, Demo 57, Movie 18) plays in dm02 while Billy stays in dm0b,
    //          where single-player keeps him for his 5:00 run (dm0b T1). Billy's player saw none of the three.
    // (TogetherEvent is declared before EventBarrier.)
    struct TogetherEventRow
    {
        uint16_t room; // the trigger whose script reaches the event ops
        uint8_t trigger;
        TogetherEvent mode;
        const char* what;
    };

    inline std::span<const TogetherEventRow> TogetherEvents()
    {
        static const TogetherEventRow table[] = {
            {rooms::tr00, 2, TogetherEvent::Pull, "the train crash: Demo 20 / 19 and Movie 7"},
            {rooms::dm02, 5, TogetherEvent::Watch, "Rebecca's fall: Movie 17, Demo 57, Movie 18"},
        };
        return table;
    }

    inline TogetherEvent TogetherEventOf(uint16_t triggerRoom, uint8_t trigger)
    {
        if (triggerRoom == kNoRoom || trigger == kNoTrigger)
            return TogetherEvent::No;
        for (const TogetherEventRow& e : TogetherEvents())
            if (e.room == triggerRoom && e.trigger == trigger)
                return e.mode;
        return TogetherEvent::No;
    }

    // The table, from Billy-and-Rebecca-Splits (Normal campaign). Specific rows first; the generic
    // rows (room kNoRoom) at the end are the fallback for every other room.
    inline std::span<const SplitRule> SplitTable()
    {
        using enum SplitId;
        using O = SplitOp;
        using A = CoopAction;
        using R = Role;
        namespace r = rooms;
        static const SplitRule table[] = {
            // #1 Start: solo Rebecca. Billy isn't a partner until he joins in tr0f (Flag 99; Flag 48 = 0,
            // Flag 64 = 0 before).
            {PreJoin, O::Start, kNoRoom, kNoTrigger, A::SpectateBegin, 0, R::Play, R::Spectate, 0xFFFF, TrainPartner,
             "New game: the Billy player spectates Rebecca until Billy joins in tr0f (T5/T6/T10)"},
            // #2 tr0f: T4 (zone 3) sets Flag 98 and plays PlayMovie 3 (Marcus). The join is whichever
            // of T5 (Marcus dead), T6 (zone 4, the stairs) or T10 (Rebecca's HP 1..40) comes first:
            // Flag 99, PlayMovie 4, SubMove 0, Flag 48, TraceOn, Flag 64, Demo_Start 26.
            {TrainPartner, O::SubMove, r::tr0f, kNoTrigger, A::PullOther, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Billy joins: his player's character is put next to Rebecca in tr0f"},
            {TrainPartner, O::TraceOn, r::tr0f, kNoTrigger, A::SpectateEnd, 0, R::Play, R::Play, 0xFFFF, None,
             "Billy joins: the Billy player takes control of Billy (Flag 48 = 1)"},
            // #3 tr00 T3: who stays is chosen (Flag 109), CharChange2, TraceOff, TimeAttack 3:30.
            {TrainBrake, O::CharChange2, r::tr00, 3, A::KeepOwn, 0, R::Play, R::Wait, 109, None,
             "Each keeps their own character: the runner (Flag 109 = 0: Rebecca) goes to tr0a, the other waits at the brake"},
            {TrainBrake, O::TraceOff, r::tr00, 3, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "No AI partner to leave behind"},
            {TrainBrake, O::TimeAttack, r::tr00, 3, A::HostTimer, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "3:30 brake timer: the host's (TimerSync)"},
            {TrainBrake, O::CharChange2, r::tr0a, 4, A::KeepOwn, 0, R::Play, R::Play, 0xFFFF, None,
             "Card used (Flag 113): the waiting player is free; tr00 T2 runs on its own PC"},
            {TrainBrake, O::CharChange2, r::tr0a, 5, A::KeepOwn, 0, R::Play, R::Play, 0xFFFF, None,
             "Card used (Flag 113): the waiting player is free; tr00 T2 runs on its own PC"},
            // #4 tr00 T2: TimeAttackEnd, SubMove [0], TraceOn, PlayMovie 7 -> sh1e.
            {TrainCrash, O::TimeAttackEnd, r::tr00, 2, A::HostTimer, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Stop the brake timer"},
            {TrainCrash, O::SubMove, r::tr00, 2, A::PullOther, 0, R::Play, R::Play, 0xFFFF, None,
             "Both players into tr00 before the crash movie"},
            {TrainCrash, O::TraceOn, r::tr00, 2, A::Skip, 0, R::Play, R::Play, 0xFFFF, None, "Rejoined"},
            // #5 sh1d T8 (Billy's winch, TraceOff) -> T15 (Rebecca takes the Facility Key: Demo_Start 51, CharChange2 to Billy).
            {Centurion, O::TraceOff, r::sh1d, 8, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Billy at the winch, Rebecca into the cage: both players walk there themselves"},
            {Centurion, O::CharChange2, r::sh1d, 15, A::KeepOwn, kBilly, R::Spectate, R::Play, 0xFFFF, CenturionDead,
             "Rebecca is caged: her player spectates Billy's Centurion fight until T9"},
            // #6 sh1d T9: Centurion dead, Demo_Start 52, TraceOn.
            {CenturionDead, O::TraceOn, r::sh1d, 9, A::SpectateEnd, 0, R::Play, R::Play, 0xFFFF, None, "Rebecca is free again"},
            // #7 dm0b T5 (SubAreaCheck, CharChange2 to Rebecca, TraceOff, door -> dm02); dm02 T5 (panel, fall, CharChange2 to Billy, timer 5:00).
            {BasementTrapdoor, O::SubAreaCheck, r::dm0b, 5, A::BothPresent, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Both players at the vent"},
            {BasementTrapdoor, O::CharChange2, r::dm0b, 5, A::KeepOwn, kRebecca, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Only Rebecca enters the vent: the door runs on the Rebecca PC; on the Billy PC the script ends here"},
            {BasementTrapdoor, O::TraceOff, r::dm0b, 5, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "No AI partner to leave behind"},
            {BasementTrapdoor, O::TraceOff, r::dm02, 5, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "No AI partner"},
            {BasementTrapdoor, O::CharChange2, r::dm02, 5, A::KeepOwn, kBilly, R::Spectate, R::Play, 0xFFFF, BasementRescue,
             "Rebecca falls into dm05: her player spectates Billy's 5:00 run until dm05 T5"},
            // #8 dm05 T5: Billy rescues Rebecca. TimeAttackEnd, demos, movies, TraceOn.
            {BasementRescue, O::TimeAttackEnd, r::dm05, 5, A::HostTimer, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Stop the 5:00 timer"},
            {BasementRescue, O::TraceOn, r::dm05, 5, A::SpectateEnd, 0, R::Play, R::Play, 0xFFFF, None, "Rebecca is rescued"},
            // #9 ch03 T2: cable car (Flag 216 + SubAreaCheck). Demo_Start 90, PlayMovie 21, CharChange2 to Rebecca, SubDelete (Billy).
            {CableCar, O::SubAreaCheck, r::ch03, 2, A::BothPresent, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Both players on the cable car"},
            {CableCar, O::CharChange2, r::ch03, 2, A::KeepOwn, kRebecca, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Rebecca goes on; on the Billy PC the script ends here"},
            {CableCar, O::SubDelete, r::ch03, 2, A::SpectateBegin, 0, R::Play, R::Spectate, 0xFFFF, PlantReunion,
             "Billy is gone (with his bag) until pl0f T4: the Billy player spectates Rebecca from ch03 through bt00..bt04 and pl00..pl0f"},
            // #10 pl0f T4: PlayMovie 31, TraceOn.
            {PlantReunion, O::TraceOn, r::pl0f, 4, A::SpectateEnd, 0, R::Play, R::Play, 0xFFFF, None,
             "Billy is back: the Billy PC (already in pl0f, following Rebecca) puts him back in play next to her"},
            // #11 pl18 T2 (gated by pl20 T4): TimeAttack 5:00, CharChange2 to Billy. AI Rebecca turns 4 valves.
            {QueenLeech2, O::SubAreaCheck, r::pl20, 4, A::BothReady, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Both players actioned the lift (a together door: TogetherDoors)"},
            {QueenLeech2, O::TraceOn, r::pl20, 4, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "No AI partner to call"},
            {QueenLeech2, O::TimeAttack, r::pl18, 2, A::HostTimer, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "5:00 timer: the host's (TimerSync)"},
            {QueenLeech2, O::CharChange2, r::pl18, 2, A::KeepOwn, 0, R::Play, R::Play, 0xFFFF, None,
             "Each keeps their own character: Billy fights, the Rebecca player turns the 4 valves (the AI's job in single-player)"},
            // Section 4: puzzle TraceOffs. Two players walk where they like: no AI partner to leave.
            {PuzzleTraceOff, O::TraceOff, r::tr06, 4, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Hookshot to tr0e"},
            {PuzzleTraceOff, O::TraceOff, r::tr0e, 2, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Floor drop"},
            {PuzzleTraceOff, O::TraceOff, r::tr11, 3, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Power cable drop"},
            {PuzzleTraceOff, O::TraceOff, r::sh0e, 10, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "3F lift: the operator stays"},
            {PuzzleTraceOff, O::TraceOff, r::sh1a, kNoTrigger, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Battery alcove (T6/T7/T12/T13)"},
            {PuzzleTraceOff, O::TraceOff, r::dm0a, kNoTrigger, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Zones (T6/T8/T15/T16)"},
            {PuzzleTraceOff, O::TraceOff, r::ch00, 2, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Gate while Flag 213 = 0"},
            {PuzzleTraceOff, O::TraceOff, r::ch01, 2, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Hookshot to ch02"},
            {PuzzleTraceOff, O::TraceOff, r::ch0d, 2, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Hookshot to ch0b"},
            {PuzzleTraceOff, O::TraceOff, r::ch03, 3, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Hookshot to ch05"},
            {PuzzleTraceOff, O::TraceOff, r::bt02, 6, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "1-person lift"},
            {PuzzleTraceOff, O::TraceOff, r::pl01, 7, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Platform lift"},
            {PuzzleTraceOff, O::TraceOff, r::pl0b, kNoTrigger, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Lift (T3), Rebecca-only gondola (T4)"},
            {PuzzleTraceOff, O::TraceOff, r::pl13, 4, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Platform lift"},
            // Section 5: gates that need both characters: SubAreaCheck / TraceCheck against real players.
            // tr02 T1 (the key card door): a together door (TogetherDoors): it goes once both players actioned it
            // (16 Dec: each PC answered "both in the room" at its own moment; the guest went on alone and the host
            // was left with the message). tr00 T3 waits behind tr01 T1's fade to black for the partner: before the
            // brake (Flag 121) the other player is pulled in, the softlock's fallback.
            {CoopGate, O::SubAreaCheck, r::tr02, 1, A::BothReady, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Before the brake split: both actioned the key card door (a together door)"},
            {CoopGate, O::TraceCheck, r::tr02, 1, A::BothReady, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Before the brake split: both actioned the key card door (a together door)"},
            {CoopGate, O::SubAreaCheck, r::sh1f, 4, A::BothReady, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Into the Main Hall: both actioned the door (a together door), not the SubMove that called the partner from anywhere"},
            {CoopGate, O::SubAreaCheck, r::tr00, 3, A::GatherHere, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "The brake split waits for both: the other player is pulled into tr00 (not once the brake started)", 121},
            {CoopGate, O::TraceOn, r::tr01, kNoTrigger, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "tr01 T1 calls the partner"},
            // Generic fallbacks (any room).
            {None, O::CharChange, kNoRoom, kNoTrigger, A::KeepOwn, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Each keeps their own character"},
            {None, O::CharChange2, kNoRoom, kNoTrigger, A::KeepOwn, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Each keeps their own character"},
            {None, O::TraceOff, kNoRoom, kNoTrigger, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "No AI partner to leave behind"},
            {None, O::TraceOn, kNoRoom, kNoTrigger, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "No AI partner to call"},
            {None, O::SubPause, kNoRoom, kNoTrigger, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "The partner is a player: not paused"},
            {None, O::SubContinue, kNoRoom, kNoTrigger, A::Skip, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "The partner is a player"},
            {None, O::SubMove, kNoRoom, kNoTrigger, A::PullOther, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Put the partner here: pull the other player into this room"},
            {None, O::SubDelete, kNoRoom, kNoTrigger, A::SpectateBegin, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Only in ch03: see CableCar"},
            {None, O::SubAreaCheck, kNoRoom, kNoTrigger, A::BothPresent, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "Partner here = the other player is in this room"},
            // TraceCheck (0x569F80) is sPlayer::isPlayerTrace() (team mode) with a partner whose think state isn't 2: "the
            // partner walks through the next door with me". The other player never does: dm0a T4 and sh12 T4 (the doors
            // out) clear their room's flags (394; 411, effects 37-40) when the partner isn't in the room or follows, so
            // "both in the room" cleared them under the other player who stays. tr02 T1 keeps its gate (section 5).
            {None, O::TraceCheck, kNoRoom, kNoTrigger, A::NotFollowing, 0, R::Unchanged, R::Unchanged, 0xFFFF, None,
             "The other player doesn't follow through this PC's door"},
            {None, O::TimeAttack, kNoRoom, kNoTrigger, A::HostTimer, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "The host's timer (TimerSync)"},
            {None, O::TimeAttackEnd, kNoRoom, kNoTrigger, A::HostTimer, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "The host's timer (TimerSync)"},
            {None, O::GameOver, kNoRoom, kNoTrigger, A::EndBoth, 0, R::Unchanged, R::Unchanged, 0xFFFF, None, "Game over for both"},
        };
        return table;
    }

    // The row for an op: (room, trigger) first, then (room, any trigger), then the generic row.
    inline const SplitRule* FindSplitRule(uint16_t room, uint8_t trigger, SplitOp op)
    {
        const SplitRule* anyTrigger = nullptr;
        const SplitRule* generic = nullptr;
        for (const SplitRule& r : SplitTable())
        {
            if (r.op != op)
                continue;
            if (r.room == room && r.room != kNoRoom && r.trigger == trigger)
                return &r;
            if (r.room == room && r.room != kNoRoom && r.trigger == kNoTrigger && !anyTrigger)
                anyTrigger = &r;
            if (r.room == kNoRoom && !generic)
                generic = &r;
        }
        return anyTrigger ? anyTrigger : generic;
    }

    inline int CharacterIndex(uint8_t character) { return character == kBilly ? 1 : 0; }
    inline uint8_t OtherCharacter(uint8_t character) { return character == kBilly ? kRebecca : kBilly; }

    // What the glue does at a split op.
    struct SplitOutcome
    {
        const SplitRule* rule = nullptr;
        CoopAction action = CoopAction::RunAsIs;
        bool runOriginal = true; // call the op's original handler (else return "done" without it)
        bool endScript = false;  // the op forces the other character: end this script thread here
        int result = -1;         // SubAreaCheck / TraceCheck: the value the op returns (0 / 1)
        bool pulled = false;     // a PullRequest (reason Split) was queued for the other player
        bool rolesChanged = false;
    };

    // Story flags the split state is derived from after a load (Billy-and-Rebecca-Splits section 3).
    namespace flags
    {
        inline constexpr uint16_t kPartnerJoined = 99;  // tr0f T5 / T6 / T10 (98 is T4, the Marcus movie before it)
        inline constexpr uint16_t kBrakeStarted = 121;  // tr00 T3
        inline constexpr uint16_t kBrakeRunner = 109;   // 0: Rebecca runs, 1: Billy runs
        inline constexpr uint16_t kCardUsed = 113;      // tr0a T4/T5
        inline constexpr uint16_t kTrainCrashed = 108;  // tr00 T2
        inline constexpr uint16_t kCaged = 178;         // sh1d T15
        inline constexpr uint16_t kCenturionDead = 177; // sh1d T9
        inline constexpr uint16_t kTrapdoor = 192;      // dm02 T5
        inline constexpr uint16_t kRescued = 197;       // dm05 T5
        inline constexpr uint16_t kCableCar = 217;      // ch03 T2
        inline constexpr uint16_t kReunion = 258;       // pl0f T4
    }

    // Roles of both characters across the story splits. Both PCs compute the same rows from the
    // same ops; whichever PC runs an op sends a SplitDirective with the new roles (absolute, so a
    // repeat is harmless), and the host sends its state on connect.
    class SplitPolicy
    {
    public:
        SplitPolicy(Player self = Player::Host, uint8_t localCharacter = kRebecca) : m_self(self), m_local(localCharacter) {}

        Player Self() const { return m_self; }
        uint8_t LocalCharacter() const { return m_local; }
        // The players swapped characters (swap.h): the roles stay with the characters.
        void SetLocalCharacter(uint8_t character) { m_local = character; }
        void SetConnected(bool c) { m_connected = c; }
        void SetRoom(Player p, uint16_t room) { m_rooms[static_cast<int>(p)] = room; }
        uint16_t RoomOf(Player p) const { return m_rooms[static_cast<int>(p)]; }
        // A together door's go (DoorHandshake: both players actioned it): its gate is open on this PC's run of it
        // until the door op (ClearDoorGo) or a new go.
        void SetDoorGo(uint16_t room, uint8_t trigger) { m_go = {room, trigger}; }
        void ClearDoorGo() { m_go = {}; }
        bool DoorGo(uint16_t room, uint8_t trigger) const { return m_go.room == room && m_go.trigger == trigger && room != kNoRoom; }
        // A together door's gate is open: both players actioned it (the go), or the other player is already in the
        // door's room (it went through first some other way: a load, a resync, a pull).
        bool TogetherGateOpen(uint16_t room, uint8_t trigger) const
        {
            const TogetherDoor* d = FindTogetherDoor(room, trigger);
            return DoorGo(room, trigger) || (d != nullptr && RoomOf(Other(m_self)) == d->toRoom);
        }

        // This PC's own run of a together door's trigger reached its door op (TogetherDoors): the other player goes
        // through the same door into the same room (PullRequest, reason Split, with the door's entry), unless it is
        // there already. True when the pull was sent (the glue notes it: that room's events wait for the player).
        bool OnTogetherDoor(uint16_t room, uint8_t trigger, Outbox& out)
        {
            const TogetherDoor* d = FindTogetherDoor(room, trigger);
            if (!m_connected || d == nullptr || RoomOf(Other(m_self)) == d->toRoom)
                return false;
            PullRequest p;
            p.room = d->toRoom;
            p.entry = d->toEntry;
            p.reason = PullReason::Split;
            Post(out, StoryMessage::PullRequest, p);
            return true;
        }

        Role RoleOf(uint8_t character) const { return m_roles[CharacterIndex(character)]; }
        SplitId EndsAt(uint8_t character) const { return m_endsAt[CharacterIndex(character)]; }
        SplitId Current() const { return m_split; }
        bool LocalSpectating() const { return RoleOf(m_local) == Role::Spectate; }
        // With no other player (the session is down): the character this PC plays alone, as single-player
        // would after the split's zap: its own, unless the split leaves it out of play (Spectate or Wait)
        // while the other one plays. Before, a host whose Rebecca waited at the brake (split 3) kept her
        // when the guest's Billy left: she couldn't move, and the brake's timer ran out.
        uint8_t SoloCharacter() const
        {
            uint8_t other = OtherCharacter(m_local);
            return RoleOf(m_local) != Role::Play && RoleOf(other) == Role::Play ? other : m_local;
        }
        // This player spectates a split that began with SubDelete (#9, the ch03 cable car): in
        // single-player the game deleted this character there, and the split's end respawns it from
        // the room's arrange (pl0f T4 SetEnemyFlag 95). The spectator's PC deletes its own character
        // too, or the respawn makes a second unit (cPlayerThink.cpp:1022).
        bool LocalDeletedBySplit() const
        {
            if (!LocalSpectating() || m_split == SplitId::None)
                return false;
            for (const SplitRule& r : SplitTable())
                if (r.split == m_split && r.op == SplitOp::SubDelete && r.action == CoopAction::SpectateBegin)
                    return true;
            return false;
        }

        // The other player's character is out of play and away from the playing character: in
        // single-player the fall (#7, dm02 T5's EventProc 44) moves Rebecca into dm05 until Billy's
        // rescue. On the PC that plays, that unit is neither the AI's nor the network's then: it stays
        // hidden (parked) with no AI think, or the AI ran her next to Billy in his room (she followed
        // him into the spectator's warps and could shoot his enemies). In the other spectates (the
        // new game, the Centurion's cage) the character is where the AI partner of single-player is.
        bool PeerOutOfWorld() const
        {
            if (!m_connected || RoleOf(OtherCharacter(m_local)) != Role::Spectate)
                return false;
            return m_split == SplitId::BasementTrapdoor;
        }

        // With no other player (it dropped, or hasn't joined again yet), this player goes on as in
        // single-player: in the Centurion's split that means playing Billy while Rebecca stays caged as
        // the AI partner (sh2a puts her there), not walking Rebecca out of the cage next to him. Only
        // that split: in the others the spectator's character is not in the room (the fall), deleted (the
        // cable car) or not in the game yet (before the join). Read from a policy made FromFlags.
        bool SoloPlaysOther() const { return LocalSpectating() && m_split == SplitId::Centurion; }

        // Before Billy's join (#1, PreJoin, until TrainPartner) the spectator's character isn't a player
        // character yet: once tr08 T11 created it after Demo 2 (PlayerEquip 0x30000, PlayerEventStart 0) it
        // is the story's NPC, idle in tr08 until the join, and both PCs run that script. The spectator's PC
        // shows it where the game puts it, as the host does, instead of parking it (the guest saw no Billy
        // in tr08, Dec 2026).
        bool LocalIsStoryNpc() const { return LocalSpectating() && m_split == SplitId::PreJoin; }

        // Where single-player keeps the spectator's character during the split, if it stays in a room of
        // the playing character: the Centurion's cage in sh1d / sh2a (base room 65), where sh1d T15's
        // CheckBgChange carries the caged Rebecca on the PC that plays (read there in game, Dec 2026).
        // The spectator's own PC never gets her there (its park keeps her at the key, below the cage).
        bool SpectatorPlace(uint16_t baseRoom, float pos[3], float& yaw) const
        {
            if (!LocalSpectating() || m_split != SplitId::Centurion || baseRoom != rooms::sh1d)
                return false;
            pos[0] = kCagePos[0];
            pos[1] = kCagePos[1];
            pos[2] = kCagePos[2];
            yaw = kCageYaw;
            return true;
        }
        static constexpr float kCagePos[3] = {2904.0f, 2275.0f, 1745.0f};
        static constexpr float kCageYaw = 0.0f;

        // A split op ran in a local script. `getFlag` reads a story flag (for roleFlag rows).
        // `pos`/`yaw`: the local player's (where a pulled player is put).
        SplitOutcome OnLocalOp(uint16_t room, uint8_t trigger, SplitOp op, const std::function<bool(uint16_t)>& getFlag, const float pos[3],
                               float yaw, Outbox& out)
        {
            SplitOutcome o;
            o.rule = FindSplitRule(room, trigger, op);
            if (!m_connected || !o.rule)
                return o; // single-player: the op as is
            const SplitRule& r = *o.rule;
            o.action = r.action;
            switch (r.action)
            {
            case CoopAction::RunAsIs:
            case CoopAction::HostTimer: // the op runs here at once; TimerSync makes the host's timer the real one
            case CoopAction::EndBoth:   // and the glue calls GameOverPolicy::OnLocalGameOverOp
                o.runOriginal = true;
                break;
            case CoopAction::KeepOwn:
            case CoopAction::Skip:
                o.runOriginal = false;
                o.endScript = r.forced != 0 && r.forced != m_local;
                break;
            case CoopAction::SpectateBegin:
            {
                // SubDelete removes the partner: on the PC that keeps playing that is the puppet of
                // the spectator, so the op runs there. On the spectator's own PC it must not run (it
                // would delete the other player's puppet): the glue hides its character instead.
                uint8_t spectator = r.billy == Role::Spectate ? kBilly : kRebecca;
                o.runOriginal = spectator != m_local;
                break;
            }
            case CoopAction::SpectateEnd:
                o.runOriginal = false;
                break;
            case CoopAction::PullOther:
            {
                o.runOriginal = false; // the partner is the other player's own character
                Player peer = Other(m_self);
                if (RoomOf(peer) != room && RoomOf(m_self) == room)
                {
                    PullRequest p;
                    p.room = room;
                    p.reason = PullReason::Split;
                    for (int i = 0; i < 3; i++)
                        p.pos[i] = pos[i];
                    p.yaw = yaw;
                    Post(out, StoryMessage::PullRequest, p);
                    o.pulled = true;
                }
                break;
            }
            case CoopAction::BothPresent:
                o.runOriginal = false;
                o.result = BothIn(room) ? 1 : 0;
                break;
            case CoopAction::BothReady:
                o.runOriginal = false;
                o.result = TogetherGateOpen(room, trigger) ? 1 : 0;
                break;
            case CoopAction::GatherHere:
            {
                o.runOriginal = false;
                o.result = BothIn(room) ? 1 : 0;
                Player peer = Other(m_self);
                bool flagSays = r.pullUnlessFlag != 0xFFFF && getFlag && getFlag(r.pullUnlessFlag);
                if (o.result == 1 || flagSays || RoomOf(m_self) != room)
                {
                    m_gather = {};
                    break;
                }
                // The check runs every frame: one pull while the other player stays in the room it was in.
                if (m_gather.valid && m_gather.room == room && m_gather.peerRoom == RoomOf(peer))
                    break;
                m_gather = {room, RoomOf(peer), true};
                PullRequest p;
                p.room = room;
                p.reason = PullReason::Split;
                for (int i = 0; i < 3; i++)
                    p.pos[i] = pos[i];
                p.yaw = yaw;
                Post(out, StoryMessage::PullRequest, p);
                o.pulled = true;
                break;
            }
            case CoopAction::NotFollowing:
                o.runOriginal = false;
                o.result = 0;
                break;
            }
            if (r.rebecca != Role::Unchanged || r.billy != Role::Unchanged)
            {
                Role rb = r.rebecca, bl = r.billy;
                if (r.roleFlag != 0xFFFF && getFlag && getFlag(r.roleFlag))
                    std::swap(rb, bl);
                o.rolesChanged = SetRoles(r.split, rb, bl, r.endsAt);
                if (o.rolesChanged)
                    SendDirective(r, rb, bl, DirectivePhase::Apply, room, trigger, out);
            }
            return o;
        }

        // SubAreaCheck against real players.
        bool BothIn(uint16_t room) const { return room != kNoRoom && RoomOf(Player::Host) == room && RoomOf(Player::Guest) == room; }

        // The peer's directive. Returns true if the glue must look at the roles (they changed, or
        // it is the host's state on connect).
        bool OnDirective(const SplitDirective& d)
        {
            if (m_haveRecv && static_cast<int32_t>(d.seq - m_recvSeq) <= 0)
                return false;
            m_haveRecv = true;
            m_recvSeq = d.seq;
            bool changed = SetRoles(d.split, d.rebecca, d.billy, d.endsAt);
            return changed || d.phase == DirectivePhase::State;
        }

        // After a load or a hard resync: roles from the story flags.
        void FromFlags(const std::function<bool(uint16_t)>& getFlag)
        {
            using namespace flags;
            m_roles[0] = m_roles[1] = Role::Play;
            m_endsAt[0] = m_endsAt[1] = SplitId::None;
            m_split = SplitId::None;
            if (!getFlag(kPartnerJoined))
                SetRoles(SplitId::PreJoin, Role::Play, Role::Spectate, SplitId::TrainPartner);
            else if (getFlag(kBrakeStarted) && !getFlag(kCardUsed) && !getFlag(kTrainCrashed))
            {
                bool billyRuns = getFlag(kBrakeRunner);
                SetRoles(SplitId::TrainBrake, billyRuns ? Role::Wait : Role::Play, billyRuns ? Role::Play : Role::Wait, SplitId::None);
            }
            else if (getFlag(kCaged) && !getFlag(kCenturionDead))
                SetRoles(SplitId::Centurion, Role::Spectate, Role::Play, SplitId::CenturionDead);
            else if (getFlag(kTrapdoor) && !getFlag(kRescued))
                SetRoles(SplitId::BasementTrapdoor, Role::Spectate, Role::Play, SplitId::BasementRescue);
            else if (getFlag(kCableCar) && !getFlag(kReunion))
                SetRoles(SplitId::CableCar, Role::Play, Role::Spectate, SplitId::PlantReunion);
        }

        // Host, on connect / after a load: the current roles.
        void SendState(Outbox& out)
        {
            SplitRule r;
            r.split = m_split;
            r.op = SplitOp::Start;
            r.endsAt = m_endsAt[0] != SplitId::None ? m_endsAt[0] : m_endsAt[1];
            SendDirective(r, m_roles[0], m_roles[1], DirectivePhase::State, kNoRoom, kNoTrigger, out);
        }

        // A spectator's PC follows the other player: the room to warp to, or kNoRoom.
        uint16_t SpectatorWarp() const
        {
            if (!m_connected || !LocalSpectating())
                return kNoRoom;
            uint16_t other = RoomOf(Other(m_self));
            return other != kNoRoom && other != RoomOf(m_self) ? other : kNoRoom;
        }

        void OnDisconnect()
        {
            m_gather = {};
            m_go = {};
            m_haveRecv = false;
            m_recvSeq = 0;
            m_sendSeq = 0;
        }

        // The peer's StorySync was made anew (StoryRestart): its SplitDirective seqs start at 1 again.
        void OnPeerRestart()
        {
            m_haveRecv = false;
            m_recvSeq = 0;
        }

    private:
        bool SetRoles(SplitId split, Role rebecca, Role billy, SplitId endsAt)
        {
            Role next[2] = {rebecca == Role::Unchanged ? m_roles[0] : rebecca, billy == Role::Unchanged ? m_roles[1] : billy};
            bool changed = next[0] != m_roles[0] || next[1] != m_roles[1];
            for (int i = 0; i < 2; i++)
            {
                m_roles[i] = next[i];
                m_endsAt[i] = next[i] == Role::Play ? SplitId::None : endsAt;
            }
            if (changed)
                m_split = split;
            return changed;
        }

        void SendDirective(const SplitRule& r, Role rebecca, Role billy, DirectivePhase phase, uint16_t room, uint8_t trigger, Outbox& out)
        {
            SplitDirective d;
            d.seq = ++m_sendSeq;
            d.split = r.split;
            d.op = r.op;
            d.room = room;
            d.trigger = trigger;
            d.action = r.action;
            d.rebecca = rebecca;
            d.billy = billy;
            d.phase = phase;
            d.endsAt = r.endsAt;
            Post(out, StoryMessage::SplitDirective, d);
        }

        Player m_self;
        uint8_t m_local;
        bool m_connected = false;
        uint16_t m_rooms[2] = {kNoRoom, kNoRoom};
        struct DoorGo
        {
            uint16_t room = kNoRoom;
            uint8_t trigger = kNoTrigger;
        } m_go; // a together door both players actioned (SetDoorGo)
        struct Gather
        {
            uint16_t room = kNoRoom;
            uint16_t peerRoom = kNoRoom;
            bool valid = false;
        } m_gather; // GatherHere's last pull
        Role m_roles[2] = {Role::Play, Role::Play};
        SplitId m_endsAt[2] = {SplitId::None, SplitId::None};
        SplitId m_split = SplitId::None;
        uint32_t m_sendSeq = 0;
        uint32_t m_recvSeq = 0;
        bool m_haveRecv = false;
    };

    // ---- Game over (Plan task 36) -----------------------------------------------------------------

    // Either player dying ends the game for both. Uses combat_format.h's PlayerDied / GameOver
    // (ids 0x1D4 / 0x1D5, parsed by EnemySync into EnemyApply::playerDied / gameOver).
    // TimeAttack timers (brake 3:30, basement 5:00, pl18 5:00) are the host's (TimerSync): only the
    // host's can run out, and its T0 GameOver reaches the guest here like a death.
    enum class GameOverAction : uint8_t
    {
        None,
        StartGameOver, // start the local game over (pushPhase 0xE / 0x5ADCA0 on the local unit)
        Retry,         // the host chose retry: load the host's save (hard resync), then Reset()
        Quit,          // the host quit to the title
        PeerChoice,    // the guest chose retry / quit: show it; the host decides
    };

    class GameOverPolicy
    {
    public:
        GameOverPolicy(Player self = Player::Host, uint8_t localCharacter = kRebecca) : m_self(self), m_local(localCharacter) {}

        bool Over() const { return m_over; }
        uint8_t WhoDied() const { return m_who; }
        void SetLocalCharacter(uint8_t character) { m_local = character; } // a swap (swap.h)
        void SetConnected(bool c) { m_connected = c; }

        // The local character died (0x5ADCA0 reached for the local unit; blocked for puppets).
        void OnLocalDeath(combat::DeathCause cause, const enemy::EnemyNetId& killer, uint32_t frame, sync::Outbox& out)
        {
            if (m_over)
                return;
            m_over = true;
            m_who = m_local;
            if (!m_connected)
                return;
            combat::PlayerDied d;
            d.character = m_local;
            d.cause = cause;
            d.killer = killer;
            d.frame = frame;
            combat::Post(out, combat::CombatMessage::PlayerDied, d);
            combat::Post(out, combat::CombatMessage::GameOver, combat::GameOver{combat::GameOverReason::PlayerDied, m_local, frame});
        }

        // The GameOver script op ran here (Alone timer in the basement, other scripted deaths).
        void OnLocalGameOverOp(uint32_t frame, sync::Outbox& out)
        {
            if (m_over)
                return;
            m_over = true;
            m_who = 0;
            if (m_connected)
                combat::Post(out, combat::CombatMessage::GameOver, combat::GameOver{combat::GameOverReason::PlayerDied, 0, frame});
        }

        GameOverAction OnRemoteDied(const combat::PlayerDied& d)
        {
            if (m_over)
                return GameOverAction::None;
            m_over = true;
            m_who = d.character;
            return GameOverAction::StartGameOver;
        }

        GameOverAction OnRemoteGameOver(const combat::GameOver& g)
        {
            switch (g.reason)
            {
            case combat::GameOverReason::PlayerDied:
                if (m_over)
                    return GameOverAction::None;
                m_over = true;
                m_who = g.character;
                return GameOverAction::StartGameOver;
            case combat::GameOverReason::Retry:
            case combat::GameOverReason::Quit:
                if (m_self == Player::Host)
                    return GameOverAction::PeerChoice;
                return g.reason == combat::GameOverReason::Retry ? GameOverAction::Retry : GameOverAction::Quit;
            }
            return GameOverAction::None;
        }

        // The local player chose retry / quit on the game over screen. The host's choice is final
        // (returned for the glue to do); the guest's is a request.
        GameOverAction Choose(bool retry, uint32_t frame, sync::Outbox& out)
        {
            if (m_connected)
                combat::Post(out, combat::CombatMessage::GameOver,
                             combat::GameOver{retry ? combat::GameOverReason::Retry : combat::GameOverReason::Quit, 0, frame});
            if (m_self == Player::Host || !m_connected)
                return retry ? GameOverAction::Retry : GameOverAction::Quit;
            return GameOverAction::None;
        }

        // After the retry load.
        void Reset()
        {
            m_over = false;
            m_who = 0;
        }

    private:
        Player m_self;
        uint8_t m_local;
        bool m_connected = false;
        bool m_over = false;
        uint8_t m_who = 0;
    };

    // ---- TimeAttack timer (M8) -------------------------------------------------------------------
    //
    // The countdown of TimeAttack (the brake's 3:30, the basement's and pl18's 5:00) is one f32 in
    // the script manager (*0xDCBEBC +0x2C, 30 ticks a second, -1.0 stopped; +0x64 mode). The game
    // counts it down in the condition of the rooms' cond-18 trigger (0x5653C0, T0 of every tr / sh /
    // dm / pl room) and in the up-cut panel (0x65D3E0); running out starts that T0 (GameOver) or,
    // in the panel, initGameOver (0x65DD58). Each PC would run its own: a menu or a room load pauses
    // only that PC's, so the two drift, and each can end the game.
    //
    // The host's timer is the real one. The host sends its state when it starts, stops or jumps, and
    // every kStateIntervalMs while it runs. The guest's timer only shows the host's: it is put on the
    // host's value (moved on by the time since that state, while the host's counts down) whenever it
    // is more than kSnapTicks off, and it never runs out (kept at kFloorTicks; the glue swallows its
    // cond 18 and the panel's game over). So only the host's timeout ends the game, and the death
    // reaches the guest through GameOverPolicy. The guest's scripts (its own runs and its replays,
    // which can branch away from the host's run by PlayerCheck) still run TimeAttack and
    // TimeAttackEnd here at once and send them as a TimerOp; the host applies it as the op would (a
    // start of a running timer or a stop of a stopped one changes nothing) and acks it in its next
    // state. The guest doesn't
    // follow a state older than its last op (ackOp), so a stop isn't undone by a state in flight. The
    // timer ops a direct playback's tail skipped and ran here anyway (EndSkippedTimer: the host's
    // run made them) aren't undone by the host's state from before them for kReplayGraceMs.
    //
    // Menus: cond 18 runs in cRoomPhaseMain's update, which waits while this PC's player is in the
    // inventory, the map or a message. In single-player the whole game waits there; in co-op the world
    // goes on (Co-op "Pausing"). So the glue counts the timer down itself in those phases
    // (CountInMenu): a host's menu doesn't stop the timer for both, the host's inventory or map is
    // closed when it runs out there (M9), and the guest's timer keeps up in a menu instead of being
    // snapped to the host's several times a second.
    struct TimerWrite
    {
        bool write = false;
        float ticks = -1.0f;
        uint8_t mode = 0;
    };

    class TimerSync
    {
    public:
        static constexpr uint32_t kStateIntervalMs = 200;
        static constexpr float kSnapTicks = 4.5f;    // 0.15 s
        static constexpr float kFloorTicks = 3.0f;   // the guest's lowest value (0.1 s): it never runs out
        static constexpr uint32_t kMaxExtrapolateMs = 1000;
        static constexpr uint32_t kAckWaitMs = 2000; // then the guest follows the host again without the ack
        static constexpr float kExpiryTicks = 30.0f; // a stop from at most 1 s left counts as running out
        static constexpr uint32_t kReplayGraceMs = 1000;
        static constexpr float kMenuFloorTicks = 0.01f; // counted in a menu: runs out at the next cond 18
        static constexpr float kSlewRate = 0.25f;       // inside the snap band: up to 0.25 s corrected a second
        static constexpr float kSlewDeadTicks = 0.1f;   // 3 ms: closer than this is left alone
        static constexpr uint32_t kSlewWindowMs = 1200; // the offset estimate: the smallest sample of the last ~6 states
        static constexpr uint8_t kMaxSamples = 8;
        // M13: the least-delayed state of the last kDelayWindowMs sets the guest's view of the
        // host's clock; a state that arrived later than that (held behind a resend on the reliable
        // channel, 10% loss: ~0.5 s) is aged by the extra delay too. Up to kMaxExcessMs.
        static constexpr uint32_t kDelayWindowMs = 8000;
        static constexpr uint32_t kMaxExcessMs = 2000;
        static constexpr uint8_t kDelaySamples = 16;
        // M13: no state for this long while the host's ticks (the reliable stream stalls for 1-2 s
        // behind resends at 10% loss): the guest's own countdown runs on; no snap or slew toward a
        // guess that stopped at kMaxExtrapolateMs.
        static constexpr uint32_t kStaleStateMs = 600;

        // The timer counted down by `step` ticks in a menu phase (no cond 18 this frame), down to
        // `floor`. The host's stops at kMenuFloorTicks, where the glue closes the inventory or map
        // (the room's cond-18 trigger runs only once it's closed); the guest's at kFloorTicks (it
        // never runs out) and keeps up with the host's, so it isn't snapped back while in a menu.
        static float CountInMenu(float ticks, float step, float floor = kMenuFloorTicks)
        {
            if (ticks < 0.0f || !(step > 0.0f) || !std::isfinite(step) || ticks <= floor)
                return ticks;
            float t = ticks - step;
            return t > floor ? t : floor;
        }

        explicit TimerSync(Player self = Player::Host) : m_self(self) {}

        void SetConnected(bool c)
        {
            if (c == m_connected)
                return;
            m_connected = c;
            m_haveSent = false;
            m_haveState = false;
            m_stateSeq = 0;
            m_sendSeq = 0;
            m_ackOp = 0;
            m_opSeq = 0;
            m_opAcked = true;
            m_replayGrace = false;
            m_newState = false;
            m_haveStepMs = false;
            m_delayCount = 0;
            m_delayNext = 0;
            m_stateExcessMs = 0;
            ClearSamples();
        }
        bool Connected() const { return m_connected; }
        // The peer's StorySync was made anew (StoryRestart). Host: the new guest's TimerOp seqs start at 1 again (the
        // old ack dropped them: a guest's TimeAttackEnd never stopped the host's timer). Guest: the new host's
        // TimerState seqs start at 1 again (the host's own seq needs nothing more: a new guest has no state yet).
        // Our own seqs go on: a message of ours already on its way to the new peer stays older than our next.
        void OnPeerRestart()
        {
            if (m_self == Player::Host)
                m_ackOp = 0;
            else
            {
                m_haveState = false;
                m_stateSeq = 0;
            }
        }
        // The guest's timer shows the host's and must not run out by itself.
        bool Follows() const { return m_connected && m_self == Player::Guest; }
        // One-way delay to the other PC (half the round trip): the guest moves the host's value on by it.
        void SetLatencyMs(uint32_t ms) { m_latencyMs = ms < 2000 ? ms : 2000; }
        // The game's frames on top of the transport (the glue: half a frame of this PC). A host state made in the host's
        // frame waits for the start of one of this PC's to be taken in, and the half round trip (the network threads'
        // ping) doesn't hold that: measured in game (16 Dec 2026, Timer-Offset), the guest's timer stood 0.93-0.95 frames
        // above the host's with none, 0.8 below with a whole frame. The unit model's frames are this delay already (a state
        // sent in a frame is taken in at the next), so it leaves it at 0.
        void SetFrameLagMs(uint32_t ms) { m_frameLagMs = ms < 100 ? ms : 100; }

        // Host, every frame: the game's timer. Sends a TimerState when needed.
        void HostStep(uint32_t nowMs, float ticks, uint8_t mode, Outbox& out)
        {
            if (!m_connected || m_self != Player::Host)
                return;
            bool running = ticks >= 0.0f;
            bool wasRunning = m_haveLast && m_lastTicks >= 0.0f;
            bool expired = wasRunning && !running && m_lastTicks <= kExpiryTicks;
            bool jumped = running && wasRunning && ticks > m_lastTicks + 1.0f; // restarted or set higher
            bool changed = !m_haveSent || m_force || running != m_sentRunning || mode != m_sentMode || jumped;
            if (changed || (running && nowMs - m_lastSendMs >= kStateIntervalMs))
            {
                TimerState s;
                s.seq = ++m_sendSeq;
                s.ackOp = m_ackOp;
                s.hostMs = nowMs;
                s.ticks = running ? ticks : -1.0f;
                s.mode = mode;
                s.flags = static_cast<uint8_t>((running ? kTimerRunning : 0) |
                                               (running && m_haveSent && m_sentRunning && ticks < m_sentTicks ? kTimerTicking : 0) |
                                               (expired ? kTimerExpired : 0));
                Post(out, StoryMessage::TimerState, s);
                // A refresh of a running timer goes unreliable: the reliable stream is ordered, and a lost
                // state held every story message behind its resend (1-2 s at 10% loss, M13). The next
                // refresh replaces a lost one, and the guest takes only newer states (seq). A start, stop,
                // mode change, jump or op ack stays reliable.
                out.back().unreliable = !changed;
                m_haveSent = true;
                m_force = false;
                m_sentRunning = running;
                m_sentTicks = s.ticks;
                m_sentMode = mode;
                m_lastSendMs = nowMs;
                m_sent = s;
                m_stats.sent++;
            }
            m_lastTicks = ticks;
            m_haveLast = true;
        }

        // Host: the guest's script ran TimeAttack / TimeAttackEnd. Returns what to write into the
        // game's timer (as the op would); the next HostStep sends the state with the ack.
        TimerWrite OnOp(const TimerOp& op, float ticks, uint8_t mode)
        {
            TimerWrite w;
            if (!m_connected || m_self != Player::Host || op.seq <= m_ackOp)
                return w;
            m_ackOp = op.seq;
            m_force = true;
            bool running = ticks >= 0.0f;
            if (op.kind == TimerOpKind::Start && !running)
                w = {true, static_cast<float>(op.ticks), op.mode};
            else if (op.kind == TimerOpKind::End && running)
                w = {true, -1.0f, mode};
            return w;
        }

        // Guest: its own script ran TimeAttack (start) or TimeAttackEnd; the op ran here too.
        void OnLocalOp(TimerOpKind kind, int32_t ticks, uint8_t mode, uint32_t nowMs, Outbox& out)
        {
            if (!Follows())
                return;
            TimerOp op;
            op.seq = ++m_opSeq;
            op.kind = kind;
            op.mode = kind == TimerOpKind::Start ? mode : 0;
            op.ticks = kind == TimerOpKind::Start ? ticks : 0;
            Post(out, StoryMessage::TimerOp, op);
            m_opAcked = false;
            m_opMs = nowMs;
        }

        // Guest: a replayed script (the host's run) ran TimeAttack / TimeAttackEnd here. The host's
        // state from before its own op may still be on its way: it doesn't start or stop the timer
        // again for kReplayGraceMs.
        void OnLocalReplayOp(uint32_t nowMs)
        {
            if (!Follows())
                return;
            m_replayOpMs = nowMs;
            m_replayGrace = true;
        }

        // Guest: the host's state.
        void OnState(const TimerState& s, uint32_t nowMs)
        {
            if (!Follows() || (m_haveState && s.seq <= m_stateSeq))
                return;
            m_stateSeq = s.seq;
            m_state = s;
            m_stateMs = nowMs;
            m_haveState = true;
            // How much later than the least-delayed recent state this one came.
            m_delays[m_delayNext] = {nowMs, static_cast<int32_t>(nowMs - s.hostMs)};
            m_delayNext = static_cast<uint8_t>((m_delayNext + 1) % kDelaySamples);
            if (m_delayCount < kDelaySamples)
                m_delayCount++;
            m_stateExcessMs = 0;
            bool any = false;
            int32_t least = 0;
            for (uint8_t i = 0; i < m_delayCount; i++)
                if (nowMs - m_delays[i].ms <= kDelayWindowMs && (!any || m_delays[i].delay - least < 0))
                {
                    least = m_delays[i].delay;
                    any = true;
                }
            int32_t excess = static_cast<int32_t>(nowMs - s.hostMs) - least;
            m_stateExcessMs = excess <= 0 ? 0 : excess > static_cast<int32_t>(kMaxExcessMs) ? kMaxExcessMs : static_cast<uint32_t>(excess);
            if (m_stateExcessMs >= 50)
                m_stats.lateStates++;
            m_stats.received++;
            m_newState = true;
            if (s.ackOp >= m_opSeq)
                m_opAcked = true;
        }

        // Guest, every frame: what to write so the game's timer shows the host's.
        TimerWrite GuestStep(uint32_t nowMs, float ticks, uint8_t mode)
        {
            TimerWrite w;
            if (!Follows())
                return w;
            bool running = ticks >= 0.0f;
            uint32_t dt = m_haveStepMs ? nowMs - m_lastStepMs : 0;
            m_lastStepMs = nowMs;
            m_haveStepMs = true;
            bool waitAck = !m_opAcked && nowMs - m_opMs < kAckWaitMs;
            if (m_replayGrace && nowMs - m_replayOpMs >= kReplayGraceMs)
                m_replayGrace = false;
            if (!m_haveState || waitAck || (m_replayGrace && running != m_state.Running()))
            {
                // Our own op is on its way (or nothing heard yet): leave the game's value, but it
                // must not run out here.
                if (running && ticks < kFloorTicks)
                    w = {true, kFloorTicks, mode};
                ClearSamples();
                return w;
            }
            if (!m_state.Running())
            {
                ClearSamples();
                if (running)
                {
                    w = {true, -1.0f, mode};
                    m_stats.snaps++;
                }
                return w;
            }
            float expect = Expected(nowMs);
            if (running && mode == m_state.mode && m_state.Ticking() && nowMs - m_stateMs > kStaleStateMs)
            {
                // Nothing heard for a while: keep counting here (cond 18 does), only the floor.
                m_stats.staleFrames++;
                if (ticks < kFloorTicks)
                    w = {true, kFloorTicks, mode};
                return w;
            }
            if (!running || mode != m_state.mode || std::fabs(ticks - expect) > kSnapTicks)
            {
                w = {true, expect, m_state.mode};
                m_stats.snaps++;
                ClearSamples();
                m_newState = false;
                return w;
            }
            // Inside the snap band: slew. Each new state gives a sample of how far the host's timer
            // is from this one; the smallest of the last kSlewWindowMs is the estimate (a state that
            // waited longer before this PC read it makes the host's look higher, never lower). The
            // timer is moved toward it by at most kSlewRate of the frame's time, and only past
            // kSlewDeadTicks, so the two converge without a jump. The guest's offset stayed at a
            // steady 0.13 s in M11 (the start of its own TimeAttack replay), inside the band.
            if (!m_state.Ticking())
                ClearSamples(); // the host's timer stands still (a load, a held event): only the snap
            else if (m_newState)
                AddSample(nowMs, expect - ticks);
            m_newState = false;
            float est;
            float out = ticks;
            if (Estimate(nowMs, est) && std::fabs(est) > kSlewDeadTicks && dt > 0)
            {
                float maxStep = static_cast<float>(dt < 100 ? dt : 100) * kTimerTicksPerSecond / 1000.0f * kSlewRate;
                float c = est > maxStep ? maxStep : est < -maxStep ? -maxStep : est;
                out = ticks + c;
                for (uint8_t i = 0; i < m_sampleCount; i++)
                    m_samples[i].err -= c;
                m_stats.slewTicks += std::fabs(c);
            }
            if (out < kFloorTicks)
                out = kFloorTicks;
            if (out != ticks)
                w = {true, out, mode};
            return w;
        }

        // Guest: the estimated offset of the host's timer from this one (ticks; + the host's shows
        // more), false without a sample.
        bool Estimate(uint32_t nowMs, float& est) const
        {
            bool any = false;
            for (uint8_t i = 0; i < m_sampleCount; i++)
                if (nowMs - m_samples[i].ms <= kSlewWindowMs && (!any || m_samples[i].err < est))
                {
                    est = m_samples[i].err;
                    any = true;
                }
            return any;
        }

        // Guest: the host's timer now, as far as this PC knows (-1 stopped or not heard).
        float Expected(uint32_t nowMs) const
        {
            if (!m_haveState || !m_state.Running())
                return -1.0f;
            float v = m_state.ticks;
            if (m_state.Ticking())
            {
                uint32_t since = nowMs - m_stateMs;
                if (since > kMaxExtrapolateMs)
                    since = kMaxExtrapolateMs;
                v -= static_cast<float>(since + m_stateExcessMs + m_latencyMs + m_frameLagMs) * kTimerTicksPerSecond / 1000.0f;
            }
            return v < kFloorTicks ? kFloorTicks : v;
        }

        const TimerState& LastState() const { return m_state; }
        const TimerState& LastSent() const { return m_sent; }
        bool HaveState() const { return m_haveState; }
        bool OpPending() const { return !m_opAcked; }

        struct Stats
        {
            uint32_t sent = 0;
            uint32_t received = 0;
            uint32_t snaps = 0;
            float slewTicks = 0; // the guest's slew corrections, in total
            uint32_t lateStates = 0; // states 50 ms or more later than the least-delayed recent one (aged by it)
            uint32_t staleFrames = 0; // frames counted here alone: no state for kStaleStateMs
        };
        const Stats& GetStats() const { return m_stats; }

    private:
        Player m_self;
        bool m_connected = false;
        uint32_t m_latencyMs = 0;
        uint32_t m_frameLagMs = 0;
        // Host
        bool m_haveSent = false;
        bool m_force = false;
        bool m_sentRunning = false;
        float m_sentTicks = -1.0f;
        uint8_t m_sentMode = 0;
        uint32_t m_lastSendMs = 0;
        bool m_haveLast = false;
        float m_lastTicks = -1.0f;
        uint32_t m_sendSeq = 0;
        uint32_t m_ackOp = 0;
        TimerState m_sent;
        // Guest
        bool m_haveState = false;
        uint32_t m_stateSeq = 0;
        uint32_t m_stateMs = 0;
        uint32_t m_stateExcessMs = 0;
        struct Delay
        {
            uint32_t ms;
            int32_t delay; // arrival - hostMs (includes the clock offset)
        };
        Delay m_delays[kDelaySamples] = {};
        uint8_t m_delayCount = 0;
        uint8_t m_delayNext = 0;
        TimerState m_state;
        uint32_t m_opSeq = 0;
        uint32_t m_opMs = 0;
        bool m_opAcked = true;
        uint32_t m_replayOpMs = 0;
        bool m_replayGrace = false;
        bool m_newState = false;
        bool m_haveStepMs = false;
        uint32_t m_lastStepMs = 0;
        struct Sample
        {
            uint32_t ms;
            float err;
        };
        Sample m_samples[kMaxSamples] = {};
        uint8_t m_sampleCount = 0;
        uint8_t m_sampleNext = 0;
        void ClearSamples()
        {
            m_sampleCount = 0;
            m_sampleNext = 0;
        }
        void AddSample(uint32_t ms, float err)
        {
            m_samples[m_sampleNext] = {ms, err};
            m_sampleNext = static_cast<uint8_t>((m_sampleNext + 1) % kMaxSamples);
            if (m_sampleCount < kMaxSamples)
                m_sampleCount++;
        }
        Stats m_stats;
    };

    // ---- StorySync: the four together -------------------------------------------------------------

    struct StoryConfig
    {
        Player self = Player::Host;
        uint8_t localCharacter = kRebecca;
        TriggerConfig triggers;
        BarrierConfig barrier; // self / ranTrigger are filled in by StorySync
        // Whether a script thread of (room, trigger) runs on this PC now (its own run, a replay of the
        // other player's or the rest of one after a direct playback). Empty: never (no directive waits).
        std::function<bool(uint16_t room, uint8_t trigger)> triggerRunning;
    };

    struct HeardTrigger
    {
        TriggerFired m;
        RemoteTriggerResult result = RemoteTriggerResult::Replay;
    };

    struct StoryApply : BarrierApply
    {
        std::vector<HeardTrigger> heard;            // every TriggerFired received and what was done (log)
        std::vector<TriggerFired> replays;          // 0x57F800(room, index, type) through the hook,
                                                    // then apply the rest of the received messages next frame
        std::vector<SplitDirective> directives;     // roles changed by the peer
        std::vector<SplitDirective> heldDirectives; // the peer's directives that wait for this PC's copy of their trigger (log)
        std::vector<TimerOp> timerOps;              // host: the guest's TimeAttack / TimeAttackEnd (TimerSync::OnOp)
        uint16_t spectatorWarp = kNoRoom;           // spectating: follow the other player into this room
        std::vector<ObjectState> objects;           // room objects the other player's action moved (object_mirror.h)
        std::vector<ItemFetch> fetches;             // the other player's run gives this player's character an item
        struct DoorHeard
        {
            DoorReady m;
            DoorStep step = DoorStep::None;
        };
        std::vector<DoorHeard> doors;               // the other player's together door signals and what they started here
        bool peerRestart = false;                   // the peer's StorySync was made anew: its seqs start again (log)

        void Clear() { *this = StoryApply{}; }
    };

    struct StoryStats
    {
        uint32_t received = 0;
        uint32_t rejected = 0;
        uint32_t restartsSent = 0;
        uint32_t restartsReceived = 0;
    };

    // Script choices (a `mes` with a choice): the PC that ran the trigger decides. Its player answers
    // and the answer is sent; the other PC's replay of that run waits at the op until the answer
    // arrives and takes it, so both PCs branch the same way (tr00 T3: Flag 109, who stays behind).
    // A script that isn't a replay (an action, a Local trigger, a trigger the other PC didn't
    // replay) is answered where it runs, except in an automatic trigger (PlayerAuto / RoomAuto),
    // which both PCs can run as their own: there the room's owner answers (M8). Disconnected, each
    // PC decides.
    // Answers are matched by (room, trigger); the other PC's next start of that trigger
    // (TriggerFired, which comes before its answer on the ordered channel) drops older answers, so
    // an answer from a run this PC never replayed can't answer a later one.
    class ChoiceAuthority
    {
    public:
        explicit ChoiceAuthority(Player self = Player::Host) : m_self(self) {}

        void SetConnected(bool c)
        {
            m_connected = c;
            if (!c)
                m_answers.clear();
        }
        bool Connected() const { return m_connected; }
        // This PC shows the choice and its player answers (replay: the script is this PC's copy of
        // the other player's run).
        bool Decides(bool replay) const { return !m_connected || !replay; }
        // The same for a trigger of a class. An automatic trigger (PlayerAuto / RoomAuto) can run on
        // both PCs as their own run: tr00 T3 (type 6) started on both in the same frame after both
        // players warped in, neither copy was a replay, and both players got "Who will stay behind?"
        // (M8). Its choice belongs to the room's owner (the host when both are in the room; the
        // guest in a room only it is in, where the host has no copy). An action or a Local trigger is
        // answered by the PC that ran it.
        bool Decides(bool replay, bool automatic, Player roomOwner) const
        {
            if (!m_connected)
                return true;
            return automatic ? roomOwner == m_self : !replay;
        }

        // This PC's player answered a choice in a script it ran: a replay of it on the other PC
        // takes the same answer.
        void OnLocalAnswer(uint16_t room, uint8_t trigger, int32_t answer, Outbox& out) const
        {
            if (m_connected)
                Post(out, StoryMessage::ChoiceResult, ChoiceResult{room, trigger, answer});
        }

        // The other PC started (room, trigger): its answers from earlier runs are stale.
        void OnRemoteTrigger(uint16_t room, uint8_t trigger)
        {
            for (size_t i = 0; i < m_answers.size();)
            {
                if (m_answers[i].m.room == room && m_answers[i].m.trigger == trigger)
                    m_answers.erase(m_answers.begin() + static_cast<std::ptrdiff_t>(i));
                else
                    i++;
            }
        }

        // This PC's rest of the other player's run (after a directly played event) starts: the answers it received
        // before the event started here are for ops before the event, which the rest doesn't run. Returns how many.
        size_t DropBefore(uint16_t room, uint8_t trigger, uint32_t beforeMs)
        {
            size_t n = m_answers.size();
            std::erase_if(m_answers, [&](const Answer& a) {
                return a.m.room == room && a.m.trigger == trigger && static_cast<int32_t>(beforeMs - a.ms) >= 0;
            });
            return n - m_answers.size();
        }

        void OnRemote(const ChoiceResult& m, uint32_t nowMs)
        {
            (void)m_self;
            if (!m_connected)
                return;
            Expire(nowMs);
            if (m_answers.size() >= kMaxAnswers)
                m_answers.erase(m_answers.begin());
            m_answers.push_back({m, nowMs});
        }

        // This PC's replay is at the choice of (room, trigger): the other player's answer, if it
        // came (oldest first; each answer is taken once).
        bool TakeAnswer(uint16_t room, uint8_t trigger, uint32_t nowMs, int32_t& answer)
        {
            Expire(nowMs);
            for (size_t i = 0; i < m_answers.size(); i++)
                if (m_answers[i].m.room == room && m_answers[i].m.trigger == trigger)
                {
                    answer = m_answers[i].m.answer;
                    m_answers.erase(m_answers.begin() + static_cast<std::ptrdiff_t>(i));
                    return true;
                }
            return false;
        }

        size_t Pending() const { return m_answers.size(); }

        static constexpr uint32_t kAnswerTtlMs = 120000;
        static constexpr size_t kMaxAnswers = 16;

    private:
        struct Answer
        {
            ChoiceResult m;
            uint32_t ms;
        };
        void Expire(uint32_t nowMs)
        {
            std::erase_if(m_answers, [nowMs](const Answer& a) { return nowMs - a.ms > kAnswerTtlMs; });
        }

        Player m_self;
        bool m_connected = false;
        std::vector<Answer> m_answers;
    };

    class StorySync
    {
    public:
        explicit StorySync(StoryConfig config)
            : m_cfg(config), m_triggers(MakeTriggerConfig(config)), m_barrier(MakeBarrierConfig(config)),
              m_splits(config.self, config.localCharacter), m_gameOver(config.self, config.localCharacter), m_choices(config.self),
              m_timer(config.self), m_doors(config.self)
        {
        }
        StorySync(const StorySync&) = delete;
        StorySync& operator=(const StorySync&) = delete;

        // The players swapped characters (swap.h): this PC plays `character` now.
        void SetLocalCharacter(uint8_t character)
        {
            m_cfg.localCharacter = character;
            m_splits.SetLocalCharacter(character);
            m_gameOver.SetLocalCharacter(character);
        }

        TriggerAuthority& Triggers() { return m_triggers; }
        EventBarrier& Barrier() { return m_barrier; }
        SplitPolicy& Splits() { return m_splits; }
        GameOverPolicy& GameOver() { return m_gameOver; }
        ChoiceAuthority& Choices() { return m_choices; }
        TimerSync& Timer() { return m_timer; }
        DoorHandshake& Doors() { return m_doors; }
        Player Self() const { return m_cfg.self; }

        // On connect (host: sends the split state) and on disconnect (frees every hold).
        void SetConnected(bool connected, Outbox& out, StoryApply& apply)
        {
            bool was = m_triggers.Connected();
            m_triggers.SetConnected(connected);
            m_barrier.SetConnected(connected, apply);
            m_splits.SetConnected(connected);
            m_gameOver.SetConnected(connected);
            m_choices.SetConnected(connected);
            m_timer.SetConnected(connected); // the host's next HostStep sends its timer
            m_doors.SetConnected(connected);  // a disconnect ends a ready state at a together door
            if (!connected && was)
            {
                m_splits.OnDisconnect();
                m_heldDirectives.clear();
                m_localOps.clear();
            }
            // A new session here (or a connection again): the peer's receive seqs start again before anything of ours.
            if (connected && !was)
            {
                Post(out, StoryMessage::Restart, StoryRestart{});
                m_stats.restartsSent++;
            }
            if (connected && !was && m_cfg.self == Player::Host)
                m_splits.SendState(out);
        }

        // Both players' rooms, in the order they're learned (as SyncSession::OnLocalRoom / PlayerRoom).
        void SetRoom(Player p, uint16_t room, uint32_t nowMs)
        {
            m_triggers.SetRoom(p, room);
            m_barrier.SetRoom(p, room, nowMs);
            m_splits.SetRoom(p, room);
        }
        // This PC's room is playable this frame (EventBarrier::SetLocalPlayable).
        void SetLocalPlayable(bool playable, uint32_t nowMs) { m_barrier.SetLocalPlayable(playable, nowMs); }

        void OnMessage(uint16_t type, const uint8_t* data, size_t size, uint32_t nowMs, Outbox& out, StoryApply& apply)
        {
            if (!IsStoryMessage(type))
                return;
            m_stats.received++;
            m_nowMs = nowMs;
            switch (static_cast<StoryMessage>(type))
            {
            case StoryMessage::Restart:
            {
                StoryRestart m;
                if (!Decode(data, size, m))
                {
                    m_stats.rejected++;
                    return;
                }
                m_triggers.OnPeerRestart();
                m_splits.OnPeerRestart();
                m_timer.OnPeerRestart();
                m_stats.restartsReceived++;
                apply.peerRestart = true;
                return;
            }
            case StoryMessage::TriggerFired:
            {
                TriggerFired m;
                if (!Decode(data, size, m))
                {
                    m_stats.rejected++;
                    return;
                }
                RemoteTriggerResult r = m_triggers.OnRemoteTrigger(m, nowMs);
                m_choices.OnRemoteTrigger(m.room, m.index);
                apply.heard.push_back({m, r});
                if (r == RemoteTriggerResult::Replay)
                    apply.replays.push_back(m);
                return;
            }
            case StoryMessage::PullRequest:
            {
                PullRequest m;
                if (!Decode(data, size, m))
                {
                    m_stats.rejected++;
                    return;
                }
                if (m.reason == PullReason::Split)
                {
                    if (m_triggers.Connected())
                    {
                        apply.pulls.push_back(m);
                        m_barrier.NotePulled(m_cfg.self, m.room, nowMs); // its events there wait for this player
                    }
                    return;
                }
                break; // event pulls: the barrier checks the serial
            }
            case StoryMessage::ChoiceResult:
            {
                ChoiceResult m;
                if (!Decode(data, size, m))
                {
                    m_stats.rejected++;
                    return;
                }
                m_choices.OnRemote(m, nowMs);
                return;
            }
            case StoryMessage::TimerState:
            {
                TimerState m;
                if (!Decode(data, size, m) || m_cfg.self != Player::Guest)
                {
                    m_stats.rejected++;
                    return;
                }
                m_timer.OnState(m, nowMs);
                return;
            }
            case StoryMessage::TimerOp:
            {
                TimerOp m;
                if (!Decode(data, size, m) || m_cfg.self != Player::Host)
                {
                    m_stats.rejected++;
                    return;
                }
                if (m_timer.Connected())
                    apply.timerOps.push_back(m);
                return;
            }
            case StoryMessage::ObjectState:
            {
                ObjectState m;
                if (!Decode(data, size, m))
                {
                    m_stats.rejected++;
                    return;
                }
                if (m_triggers.Connected())
                    apply.objects.push_back(m);
                return;
            }
            case StoryMessage::DoorReady:
            {
                DoorReady m;
                if (!Decode(data, size, m))
                {
                    m_stats.rejected++;
                    return;
                }
                apply.doors.push_back({m, m_doors.OnRemote(m, nowMs, out)});
                return;
            }
            case StoryMessage::ItemFetch:
            {
                ItemFetch m;
                if (!Decode(data, size, m))
                {
                    m_stats.rejected++;
                    return;
                }
                if (m_triggers.Connected())
                    apply.fetches.push_back(m);
                return;
            }
            case StoryMessage::SplitDirective:
            {
                SplitDirective m;
                if (!Decode(data, size, m))
                {
                    m_stats.rejected++;
                    return;
                }
                if (!m_triggers.Connected())
                    return;
                if (HoldDirective(m))
                {
                    m_heldDirectives.push_back({m, nowMs, false});
                    apply.heldDirectives.push_back(m);
                    return;
                }
                if (m_splits.OnDirective(m))
                    apply.directives.push_back(m);
                return;
            }
            default:
                break;
            }
            m_barrier.OnMessage(type, data, size, nowMs, out, apply);
        }

        // A split op ran in a script on this PC (after Splits().OnLocalOp): a held directive of that op
        // goes now (its roles are this PC's own by then, so it changes nothing).
        void OnLocalSplitOp(uint16_t room, uint8_t trigger, SplitOp op, uint32_t nowMs)
        {
            for (HeldDirective& h : m_heldDirectives)
                if (h.d.room == room && h.d.trigger == trigger && h.d.op == op)
                    h.opRan = true;
            std::erase_if(m_localOps, [nowMs](const LocalOp& l) { return static_cast<int32_t>(nowMs - l.ms) > static_cast<int32_t>(kLocalOpMemoryMs); });
            if (m_localOps.size() >= 16)
                m_localOps.pop_front();
            m_localOps.push_back({room, trigger, op, nowMs});
        }
        size_t HeldDirectives() const { return m_heldDirectives.size(); }

        // Every frame, after OnMessage.
        void Update(uint32_t nowMs, Outbox& out, StoryApply& apply)
        {
            m_nowMs = nowMs;
            ReleaseDirectives(nowMs, apply);
            m_triggers.Update(nowMs);
            m_barrier.SetSpectating(m_cfg.self, m_splits.LocalSpectating());
            m_barrier.SetSpectating(Other(m_cfg.self), m_splits.RoleOf(OtherCharacter(m_splits.LocalCharacter())) == Role::Spectate);
            m_barrier.Update(nowMs, out, apply);
            for (const PullRequest& p : m_barrier.TakeSelfPulls())
                apply.pulls.push_back(p);
            apply.spectatorWarp = m_splits.SpectatorWarp();
        }

        const StoryStats& Stats() const { return m_stats; }

    private:
        static TriggerConfig MakeTriggerConfig(const StoryConfig& c)
        {
            TriggerConfig t = c.triggers;
            t.self = c.self;
            return t;
        }
        BarrierConfig MakeBarrierConfig(const StoryConfig& c)
        {
            BarrierConfig b = c.barrier;
            b.self = c.self;
            b.ranTrigger = [this](uint16_t room, uint8_t index) { return m_triggers.RanRecently(room, index, m_nowMs); };
            return b;
        }

        // Second PC acceptance (16 Dec 2026): the peer's directive from an op in a trigger this PC is
        // running a copy of waits until this PC's copy runs that op itself, ends, or kDirectiveHoldMs
        // pass. Both PCs compute the same roles from the same ops; the directive only stands in for
        // a PC whose script doesn't get there. Seen on the guest at ~5 fps: the host's TraceOn
        // directive (tr0f T6, Billy's join) came in the frame the Movie 4 barrier released, before
        // the guest's own replay reached SubMove. The guest took Billy over in tr08, where Demo 2 left
        // him, and its SubMove then ran as tr08's and pulled the host out of tr0f into tr08 (at 60 fps
        // the guest's SubMove ran a frame before the directive came).
        static constexpr uint32_t kDirectiveHoldMs = 3000;
        struct HeldDirective
        {
            SplitDirective d;
            uint32_t sinceMs = 0;
            bool opRan = false;
        };
        std::deque<HeldDirective> m_heldDirectives;
        // The split ops this PC's scripts ran lately: a directive of one of them doesn't wait (this PC's
        // copy got there first, the order at 60 fps).
        static constexpr uint32_t kLocalOpMemoryMs = 10000;
        struct LocalOp
        {
            uint16_t room;
            uint8_t trigger;
            SplitOp op;
            uint32_t ms;
        };
        std::deque<LocalOp> m_localOps;

        bool HoldDirective(const SplitDirective& d) const
        {
            if (!m_heldDirectives.empty())
                return true; // after one that waits: in order
            if (d.phase != DirectivePhase::Apply || d.room == kNoRoom || d.trigger == kNoTrigger || !m_cfg.triggerRunning)
                return false;
            for (const LocalOp& l : m_localOps)
                if (l.room == d.room && l.trigger == d.trigger && l.op == d.op &&
                    static_cast<int32_t>(m_nowMs - l.ms) <= static_cast<int32_t>(kLocalOpMemoryMs))
                    return false;
            return m_cfg.triggerRunning(d.room, d.trigger);
        }

        void ReleaseDirectives(uint32_t nowMs, StoryApply& apply)
        {
            while (!m_heldDirectives.empty())
            {
                const HeldDirective& h = m_heldDirectives.front();
                bool running = h.d.room != kNoRoom && h.d.trigger != kNoTrigger && m_cfg.triggerRunning && m_cfg.triggerRunning(h.d.room, h.d.trigger);
                if (running && !h.opRan && static_cast<int32_t>(nowMs - h.sinceMs) < static_cast<int32_t>(kDirectiveHoldMs))
                    return;
                SplitDirective d = h.d;
                m_heldDirectives.pop_front();
                if (m_splits.OnDirective(d))
                    apply.directives.push_back(d);
            }
        }

        StoryConfig m_cfg;
        uint32_t m_nowMs = 0;
        TriggerAuthority m_triggers;
        EventBarrier m_barrier;
        SplitPolicy m_splits;
        GameOverPolicy m_gameOver;
        ChoiceAuthority m_choices;
        TimerSync m_timer;
        DoorHandshake m_doors;
        StoryStats m_stats;
    };
}
