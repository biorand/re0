// Co-op in game (issue #139): a session from the command line (--host / --join) or a Steam invite,
// and the test switches of enhanced-debug.ini's [coop] section (config.h lists them, as does the Co-op
// wiki page). Nothing here runs without a session (or an in-game test key).
//
// With role= (a session), the partner is the other player's character: a network puppet driven by
// the PlayerState messages of game_format.h.
//   * Each PC sends its own character ~30 times a second (OnLateFrame -> SendState).
//   * The partner's AI think (cPlayerSubThink vtable +0x14) is replaced (Hook_SubThinkUpdatePad). While a
//     remote state is there, the hook places the partner at the remote position (interpolated
//     interp_delay ms behind), plays the remote motion and weapon, and keeps its HP at the remote
//     HP. Without a connection (or after a disconnect) the hook runs the AI again.
//   * When the remote player is in another room, the puppet is parked: out of every scene
//     (vtable +0xD4(NULL)) and hidden (hide reason 8), so nothing updates, draws or targets it.
//     When the rooms match again it is added to the current scene (sSceneInfo::entryChara) at the
//     remote position. A local door parks it first, so it is never carried along and never keeps
//     the old room loaded.
//   * The puppet is solid for the local player (player_push.h): its own push-out and put-back
//     are off (call-site hooks), the local player's push-out blocks against it, and it passes
//     through only when a push would trap someone (an arrival on the other player, a grab, a
//     doorway); the player already there gives way to one who comes in on top of it.
//   * A status line (debugdraw) shows the role, the connection, the RTT and the remote room.
//
// Experiments (also usable without a session): character=, zap=0, partner=puppet with
// puppet_source=offset|trail, puppet_motion=, puppet_damage=0, state_log=, flag_watch=1,
// background=1, character_on_load=0. The players' collision and the inventory and map pause rule (M16,
// menu_pause.h) are fixed: no switch.
//
// Game addresses (Jan 28 2025 build), see the Co-op and Executable wiki pages.

#include "../coop/clock.h"
#include "../coop/coop.h"
#include "../coop/debug_state.h"
#include "../coop/game_format.h"
#include "../coop/player_push.h"
#include "../coop/puppet_fade.h"
#include "../coop/puppet_held.h"
#include "../coop/puppet_struggle.h"
#include "../coop/spectate.h"
#include "../coop/steam_link.h"
#include "../coop/swap.h"
#include "../coop/sync_format.h"
#include "../coop/transport.h"
#include "../coop/unpark.h"
#include "../coop/veil.h"
#include "../coop/weapon_load.h"
#include "../debugdraw.h"
#include "../guard.h"
#include "../hook.h"
#include "../loader.h"
#include "../log.h"
#include "game/arrange/sArrange.h"
#include "game/chara/player/sPlayer.h"
#include "game/chara/player/think/cPlayerSubThink.h"
#include "game/chara/sGameChara.h"
#include "game/collision/sEventCollision.h"
#include "game/costume/sPlayerCostume.h"
#include "game/event/cEventCmd.h"
#include "game/flag/sFlagManager.h"
#include "game/game_info/sGameInfo.h"
#include "game/gui/sub/sSubMenu.h"
#include "game/item/sItem.h"
#include "game/pad/sGamePad.h"
#include "game/room/sRoomControl.h"
#include "game/scene/sSceneInfo.h"
#include "game/sound/sBH0Sound.h"
#include "game/script/sEventScript.h"
#include "game/system/sGamePause.h"
#include "game/unit/sGameUnit.h"
#include "mt/sApp.h"
#include "mt/sKeyboard.h"
#include "mt/sMain.h"

#include <psapi.h>

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <utility>
#include <vector>

// Exported by name (dinput8.def) for tools/re0-inspect: see debug_state.h. Both compilers: the
// MinGW build is the one that ships.
extern "C"
{
    enhanced::coop::DebugStateData EnhancedDebugState = {{'E', 'N', 'D', 'B', 'G', '0', '1', '\0'}, enhanced::coop::kDebugStateVersion};
}

#ifdef _MSC_VER
#include <intrin.h>
#define COOP_RETURN_ADDRESS() reinterpret_cast<uintptr_t>(_ReturnAddress())
#else
#define COOP_RETURN_ADDRESS() reinterpret_cast<uintptr_t>(__builtin_return_address(0))
#endif

namespace
{
    // sPlayer
    constexpr uintptr_t kPlayerChange = 0x4ECC30;      // __thiscall(sPlayer*, int mode), ret 4
    constexpr uintptr_t kPlayerChangeCallSites[] = {0x569869, 0x58242B, 0x5824E8, 0x582964, 0x5829E6, 0x58404B,
                                                  0x5840CD, 0x5E6162, 0x607304, 0x60F115, 0x60FC71};
    constexpr uintptr_t kSetPlayerTrace = 0x4ECDF0;     // __thiscall(sPlayer*, u8 follow), ret 4
    constexpr uintptr_t kSetPlayerTraceCallSites[] = {0x512BFB, 0x569EAB, 0x569F2B, 0x5737DA, 0x59D084,
                                                   0x5E1BB3, 0x5E9255, 0x60FCCB, 0x61E43B};

    // sRoomControl::pushPhase(9) = Change (zap). 0x50395E: player think (the change key);
    // 0x4FED48: player think; 0x57FCA8: a script op. CharChange (0x5696F7) and the CharChange2 room
    // change path (0x56977C) also request it.
    constexpr uintptr_t kPushPhase = 0x610E00;    // hooked at its call sites: sRoomControl::pushPhase
    constexpr uintptr_t kPushPhaseChangeCallSites[] = {0x50395E, 0x4FED48, 0x57FCA8, 0x5696F7, 0x56977C};
    constexpr int kPhaseChange = 9;

    // Partner AI: cPlayerSubThink vtable 0xCC99B8, slot +0x14 = think (0x4F7E30), called from the
    // uPlayer update (0x513190) as think->vtbl[+0x14](unit).
    constexpr uintptr_t kSubThinkUpdatePadSlot = 0xCC99B8 + 0x14;
    constexpr uintptr_t kSubThinkUpdatePad = 0x4F7E30;        // __thiscall(cPlayerSubThink*, uPlayer*), ret 4

    // Camera: CharChange2 calls this after a swap within one scene (0x569B36).
    constexpr uintptr_t kCheckCameraAtari = 0x53F7A0;    // __thiscall(cam*, SceneInfo*, float* pos), ret 8

    // Menu pause (M16, menu_pause.h): the inventory's enter (cRoomPhaseSubScreen 0x60BF20) and the
    // map's (cRoomPhaseMap 0x60A530) turn sGameUnit pause modes 7 and 8 on; cRoomPhaseMain's update
    // already did before it requested the phase. Their leave turns them off (0x60C5B4/0x60C5C3, the
    // map's update 0x60A6E9/0x60A6F8) and stays as it is. Each late frame in such a menu sets the two
    // modes to the co-op rule's answer. A message (cRoomPhaseMessage) has modes 7 and 12, the typewriter's
    // save screen (cRoomPhaseSave) 7 and 8 (menu::PauseModesOf).
    constexpr int kMenuPauseModes[] = {7, 8, 12};
    // The menu is read from sRoomControl's phases (game::room::cRoomPhaseManager) and sSubMenu's mode (13
    // closed: 0x5D7E70 tests 13).

    // Units


    using enhanced::coop::PlayerCharacter;
    using enhanced::coop::PartnerMode;
    using enhanced::coop::PuppetSource;

    const enhanced::coop::GameOptions& Opt()
    {
        return enhanced::coop::GetConfig().game;
    }




    // Byte patches for zap=0 (from the static analysis in the Co-op wiki page).
    struct BytePatch
    {
        uintptr_t address;
        uint8_t expected[6];
        uint8_t replacement[6];
        size_t size;
        const char* what;
    };
    const BytePatch kZapPatches[] = {
        // cRoomPhaseMain update: je over the change-character key handling -> nop; jmp.
        {0x60935F, {0x0F, 0x84, 0xC3, 0x00, 0x00, 0x00}, {0x90, 0xE9, 0xC3, 0x00, 0x00, 0x00}, 6, "change-character key"},
        // cRoomPhaseMain update: je -> jmp over the partner-command key.
        {0x609527, {0x74, 0x63}, {0xEB, 0x63}, 2, "partner-command key"},
        // Inventory "Change" handler: xor eax, eax; ret 4.
        {0x5E6000, {0x83, 0xEC, 0x08, 0x53, 0x55}, {0x31, 0xC0, 0xC2, 0x04, 0x00}, 5, "inventory Change command"},
    };

    template <class T>
    T ReadAt(const void* base, size_t offset)
    {
        T v;
        std::memcpy(&v, static_cast<const uint8_t*>(base) + offset, sizeof(T));
        return v;
    }

    template <class T>
    void WriteAt(void* base, size_t offset, T v)
    {
        std::memcpy(static_cast<uint8_t*>(base) + offset, &v, sizeof(T));
    }

    ::game::chara::sPlayer* Players()
    {
        return ::game::chara::sPlayer::m_instance;
    }

    // 1 Rebecca, 2 Billy, 0 unknown (playerChange's mode numbers).
    int CharacterOf(const ::game::chara::uPlayerBase* unit)
    {
        if (unit == nullptr)
            return 0;
        auto vt = *reinterpret_cast<const uintptr_t*>(unit);
        using ::game::chara::uPlayerBase;
        if (vt == uPlayerBase::kBillyVtable || vt == uPlayerBase::kBillyDemoVtable)
            return 2;
        if (vt == uPlayerBase::kRebeccaVtable || vt == uPlayerBase::kRebeccaDemoVtable)
            return 1;
        return 0;
    }

    float YawOf(const ::game::chara::uPlayerBase* unit)
    {
        return 2.0f * std::atan2(unit->mQuat[1], unit->mQuat[3]);
    }

    int RoomOf(const ::game::chara::uPlayerBase* unit)
    {
        auto scene = unit->mpScene;
        return scene != nullptr ? static_cast<int>(scene->mRoom) : -1;
    }

    // --- Hooks --------------------------------------------------------------------------------

    bool PatchCallTo(uintptr_t site, uintptr_t expected, void* hook)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        if (p[0] != 0xE8 || site + 5 + rel != expected)
        {
            enhanced::Log("coop: unexpected code at 0x%08X; not patched", static_cast<unsigned>(site));
            return false;
        }
        uint8_t code[5] = {0xE8};
        int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
        std::memcpy(code + 1, &newRel, sizeof(newRel));
        return enhanced::WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code));
    }

    // Open items day (16 Dec 2026): the character this game played before it was alone in a split and took the one
    // the story has in play (1 Rebecca, 2 Billy; 0 none). A re-formed session gives it back (OwnCharacterForSession):
    // after the playing guest left in split 3, the waiting host was swapped to Billy, hosted the rejoin as Billy and the
    // joiner, who had played Billy, got Rebecca. Cleared by a swap of the player's own (a zap), a session's own swap,
    // and when the game is left.
    int s_soloFrom;

    // The session is down (the other player left, or the link is gone): this PC plays alone, with the
    // character the story's flags have in play. A player whose character waits (the train brake, split 3)
    // or spectates takes the other one, as the single-player zap would; -1 when that doesn't apply.
    int SoloMode()
    {
        if (!enhanced::coop::GetConfig().session || enhanced::coop::net::GetState() == enhanced::coop::net::State::Connected)
            return -1;
        return enhanced::coop::StorySoloCharacter();
    }

    int DesiredMode()
    {
        int solo = SoloMode();
        if (solo > 0)
            return solo;
        // M6: while this player spectates, the controlled unit is the other player's character (a
        // new game has no Billy until tr0f T4, so it already is; after a mid-game split such as the
        // ch03 cable car both units exist, and ApplyCharacter swaps to it).
        if (enhanced::coop::StorySpectating() || enhanced::coop::StorySoloPlaysOther())
            return Opt().character == PlayerCharacter::Billy ? 1 : Opt().character == PlayerCharacter::Rebecca ? 2 : -1;
        switch (Opt().character)
        {
        case PlayerCharacter::Rebecca:
            return 1;
        case PlayerCharacter::Billy:
            return 2;
        default:
            return -1;
        }
    }

    void __fastcall Hook_PlayerChange(::game::chara::sPlayer* players, void* /*edx*/, int mode)
    {
        uintptr_t from = COOP_RETURN_ADDRESS() - 5;
        int desired = DesiredMode();
        if (mode == 0 && Opt().blockZap)
        {
            // Alone in a split (the other player gone): the story's own zap hands this PC the character in play,
            // as in single-player (tr00's "who stays behind": blocked, Demo 13 left the runner inside the stayer).
            int solo = SoloMode();
            if (solo > 0 && players->mpControlled != nullptr && CharacterOf(players->mpControlled) != solo)
            {
                enhanced::Log("coop: alone: the game's zap from 0x%08X passes (to %s, the character the story has in play)",
                             static_cast<unsigned>(from), solo == 2 ? "billy" : "rebecca");
                if (s_soloFrom == 0)
                    s_soloFrom = CharacterOf(players->mpControlled);
                players->playerChange(0);
                return;
            }
            enhanced::Log("coop: blocked playerChange(0) (zap) from 0x%08X", static_cast<unsigned>(from));
            return;
        }
        if ((mode == 1 || mode == 2) && desired > 0 && mode != desired && Opt().characterOnLoad)
        {
            enhanced::Log("coop: playerChange(%d) from 0x%08X -> playerChange(%d) (character=%s)", mode,
                         static_cast<unsigned>(from), desired, desired == 2 ? "billy" : "rebecca");
            mode = desired;
        }
        players->playerChange(mode);
    }

    void __fastcall Hook_SetPlayerTrace(::game::chara::sPlayer* players, void* /*edx*/, uint8_t follow)
    {
        if (Opt().blockZap && follow != 0)
        {
            enhanced::Log("coop: blocked setPlayerTrace(follow) from 0x%08X",
                         static_cast<unsigned>(COOP_RETURN_ADDRESS() - 5));
            follow = 0;
        }
        players->setPlayerTrace(follow);
    }

    void __fastcall Hook_PushPhaseChange(::game::room::sRoomControl* roomControl, void* /*edx*/, int phase)
    {
        if (phase == kPhaseChange && Opt().blockZap)
        {
            enhanced::Log("coop: blocked room phase 9 (Change) from 0x%08X",
                         static_cast<unsigned>(COOP_RETURN_ADDRESS() - 5));
            return;
        }
        roomControl->pushPhase(phase);
    }

    // Local player history for puppet_source=trail.
    struct Sample
    {
        float x, y, z, yaw;
        int room;
        uint16_t motion;
        float frame;
    };
    constexpr int kTrailSize = 512;
    Sample s_trail[kTrailSize];
    int s_trailCount;
    int s_trailHead;
    uint32_t s_frame;
    uint32_t s_puppetLogFrame;

    void RecordTrail(const ::game::chara::uPlayerBase* local)
    {
        Sample& s = s_trail[s_trailHead];
        s.x = local->mPos[0];
        s.y = local->mPos[1];
        s.z = local->mPos[2];
        s.yaw = YawOf(local);
        s.room = RoomOf(local);
        s.motion = local->mMotion0;
        s.frame = local->mFrame0;
        s_trailHead = (s_trailHead + 1) % kTrailSize;
        if (s_trailCount < kTrailSize)
            s_trailCount++;
    }

    bool PuppetTarget(const ::game::chara::uPlayerBase* local, Sample& out)
    {
        switch (Opt().source)
        {
        case PuppetSource::Offset:
        {
            float yaw = YawOf(local);
            // Facing is (sin yaw, cos yaw); "right" is (cos yaw, -sin yaw).
            float c = std::cos(yaw), s = std::sin(yaw);
            out.x = local->mPos[0] + Opt().offsetX * c + Opt().offsetZ * s;
            out.y = local->mPos[1];
            out.z = local->mPos[2] - Opt().offsetX * s + Opt().offsetZ * c;
            out.yaw = yaw;
            out.room = RoomOf(local);
            out.motion = local->mMotion0;
            out.frame = local->mFrame0;
            return true;
        }
        case PuppetSource::Trail:
        {
            int delay = Opt().delay < kTrailSize ? Opt().delay : kTrailSize - 1;
            if (s_trailCount <= delay)
                return false;
            out = s_trail[(s_trailHead - 1 - delay + 2 * kTrailSize) % kTrailSize];
            return true;
        }
        default:
            return false;
        }
    }



    // --- Network puppet ---------------------------------------------------------------------------

    namespace game = enhanced::coop::game;
    namespace net = enhanced::coop::net;

    // More unit fields (see the Co-op wiki page, "Player unit layout").
    constexpr uint32_t kHideSceneChange = 2;         // setCurrentScene's hide reason
    constexpr uint32_t kHideParked = 8;              // ours: the remote player is in another room
    constexpr uint32_t kRemoteStaleMs = 5000;        // no state for this long: the AI takes over


    LARGE_INTEGER s_qpcFreq;

    // The co-op clock (clock.h): from the first reading in this process, not the PC's uptime.
    uint32_t NowMs()
    {
        if (s_qpcFreq.QuadPart == 0)
            QueryPerformanceFrequency(&s_qpcFreq);
        return enhanced::coop::CoopClockMs();
    }

    game::StateBuffer s_remote;
    uint32_t s_remoteConnection;       // net::ConnectionCount() the buffer belongs to
    uint32_t s_lastRecvMs;
    bool s_driven;                     // last frame's NetDriven()
    bool s_playableThisFrame;
    // M16: the inventory / map pause rule (menu_pause.h) and what the log reports about a menu.
    enhanced::coop::menu::MenuPause s_menuPause;
    struct MenuLog
    {
        uint32_t openedMs = 0, lastLogMs = 0, pausedMs = 0, liveMs = 0, lastMs = 0;
        uint32_t liveFrames = 0;
        size_t enemyInboxMax = 0, syncInboxMax = 0;
    } s_menuLog;
    bool s_menuPausedByUs;     // this code turned pause modes 7/8 on (not the menu's enter)
    int s_menuStaleFrames;
    uint32_t s_lastSendMs;
    uint32_t s_frameCounter;           // every late frame
    // Statistics for the periodic log line and the status line.
    uint32_t s_statSince;
    uint32_t s_sent, s_received, s_rejected, s_parks, s_unparks, s_motionSets, s_resyncs, s_speedSets;
    float s_sendRate, s_recvRate;
    uint32_t s_lastStatusFrame;
    // The health line (once a minute): frame time and queue sizes, for long sessions.
    uint64_t s_frameLastQpc;
    double s_frameSumMs, s_frameMaxMs;
    uint32_t s_frames, s_frameHitches;
    uint32_t s_healthSince;
    // The puppet's applied state, to set motion and weapon only when they change.
    uint16_t s_appliedMotion1 = 0xFFFF;
    uint32_t s_appliedWeapon = 0xFFFFFFFF;
    bool s_parkedByUs;
    float s_parkPos[3];
    ::game::chara::uPlayerBase* s_spectateParked; // this player's own character, hidden while it spectates (a mid-game split)
    const void* s_storyNpcLogged;                 // the story's NPC (before the join) logged as not parked
    float s_spectateParkPos[3]; // where the last spectating frame put it (a script op may move it after)
    bool s_spectateParkKnown;
    bool s_handBackPending;    // the session ended with a unit parked or driven: hand it back on the next playable frame
    int32_t s_puppetHpWritten = -1;    // the HP DrivePuppet wrote last
    uint32_t s_puppetGrabPhase;        // the puppet's grab phase (+0x69CC) last frame
    constexpr uint32_t kCollisionHeld = 0x300;       // +0x16EC 0x100 / 0x200: the player's damage and grab states
    enhanced::coop::held::Mirror s_held;              // the puppet's damage bits and grab phase (puppet_held.h)
    enhanced::coop::struggle::Relay s_struggleRelay;  // the remote player's struggles, for our enemies (puppet_struggle.h)
    uint16_t s_localStruggles;                        // frames our player struggled in a damage state (PlayerState)
    enhanced::coop::PuppetFade s_fade;                // the puppet's fade out / in at the remote player's doors (puppet_fade.h)
    float s_puppetAlpha = 1.0f;                       // the alpha last written (puppet and weapon)
    uint32_t s_localArrivedMs;                        // when this player's last door or warp ended (OnRoomTransitionDone)
    // Hold to swap characters (swap.h; UpdateSwap below).
    enhanced::coop::swap::Hold s_swapHold;            // the switch-character button
    enhanced::coop::swap::Coordinator s_swapCoord;    // the host's decision, the handshake
    bool s_swapCoordHost = true;                      // the role s_swapCoord was made for
    bool s_swapHolding;                               // this PC holds its characters still for the handshake
    volatile uint32_t s_swapVirtualUntil;             // bot CoopTest 30: the button held until then
    bool s_swapShortPress;                            // this frame: a press let go before 2 s (the watch's toggle)
    bool s_swapStopWatch;                             // this frame: a hold reached 2 s while watching
    uint32_t s_swapSettleUntilMs;                     // after a swap: the new puppet waits for the other PC's first state
    struct SwapPlace
    {
        bool has = false;
        int room = -1;
        float pos[3] = {};
        float yaw = 0;
        uint32_t sinceMs = 0;
    } s_swapPlace;                                    // apart: where our new character goes once its room is in
    uint32_t s_swaps;

    // The puppet's alpha (uBaseModel +0x158), its attached model's (the head model: it kept 1 and faded only when the
    // puppet was parked, 0.5 s after the body, 16 Dec 2026) and its weapon's (the uWeapon unit whose parent is the puppet).
    void SetPuppetAlpha(::game::chara::uPlayerBase* unit, float alpha)
    {
        auto attached = unit->mpAttachModel;
        if (alpha == s_puppetAlpha && unit->mTransparency == alpha && (attached == nullptr || attached->transparency() == alpha))
            return;
        unit->mTransparency = alpha;
        if (attached != nullptr)
            attached->transparency() = alpha;
        if (auto chara = ::game::chara::sGameChara::m_instance)
            for (const auto& e : chara->mUnits)
                if (e.mpUnit != nullptr && e.mpUnit->mpParent == unit)
                    e.mpUnit->mTransparency = alpha;
        s_puppetAlpha = alpha;
    }

    // What the game's release 0x516440 resets besides the +0x16EC bits and the think state: the status
    // 0x1C0, the grab phase and the attacker. Returns the status bits and phase it found.
    void ReleaseDamageState(::game::chara::uPlayerBase* unit, uint32_t& status, uint32_t& phase)
    {
        status = unit->mStatus & enhanced::coop::held::kHeldStatus;
        phase = unit->mGrabPhase;
        if (status != 0)
            unit->offPlayerFlag(enhanced::coop::held::kHeldStatus);
        if (phase != 0)
            unit->mGrabPhase = 0;
        unit->mpAttacker = nullptr;
    }

    // A unit the network no longer drives (the AI takes it, the session ended): the damage bits, status
    // and grab phase the held mirror (or a hit while driven) left, unless its own think is in a damage
    // or death state, which clears them itself.
    void ReleaseHeld(::game::chara::uPlayerBase* unit, const char* why)
    {
        auto think = unit->mpThink;
        int32_t state = think != nullptr ? think->mState : 0;
        if (state == 2 || state == 3)
            return;
        uint32_t bits = unit->mCollision & kCollisionHeld;
        if (bits != 0)
            unit->offCommonFlag(kCollisionHeld);
        uint32_t status = 0, phase = 0;
        ReleaseDamageState(unit, status, phase);
        if (bits != 0 || status != 0 || phase != 0)
            enhanced::Log("coop: %s: the partner's damage bits 0x%X, status 0x%X and grab phase %u cleared", why, bits, status, phase);
        // The attacker is gone now: an AI still in its fight or escape routine from before the network drove it
        // (routine 5 reads the attacker at step 6 with no null check: a crash at 0x4EF702 0.6 s after a takeover, when
        // the guest came back from a suspend during a grab; routine 4 asserts cPlayerSubThink.cpp:1867) starts again
        // from routine 0, as the routines' own ways out do. Other routines (the story's waits) stay.
        if (think != nullptr && *reinterpret_cast<const uintptr_t*>(think) == ::game::chara::cPlayerSubThink::kVtable)
        {
            auto sub = static_cast<::game::chara::cPlayerSubThink*>(think);
            if (enhanced::coop::held::AiRoutineNeedsTarget(sub->mAiType))
            {
                enhanced::Log("coop: %s: the partner AI's routine %d (step %d) starts again from routine 0", why, sub->mAiType, sub->mAiStep);
                sub->mAiType = 0;
                sub->mAiStep = 0;
                sub->mAiFC = 0;
            }
        }
    }
    constexpr float kParkDepth = 100000.0f;

    bool NetPartner()
    {
        return Opt().partner == PartnerMode::Network;
    }

    // The partner is the remote player's puppet now: connected, and its states are coming in.
    // Remote states are coming in (connected, recent).
    bool NetAlive()
    {
        return net::GetState() == net::State::Connected && s_remote.Count() > 0 && s_remoteConnection == net::ConnectionCount() &&
               NowMs() - s_lastRecvMs < kRemoteStaleMs;
    }

    // The partner is the remote player's puppet now: connected, its states are coming in, and the
    // remote player plays (a spectating player's state is a copy of our own character).
    bool NetDriven()
    {
        // After a mid-game spectate the partner is this player's own (parked) character until the
        // next playable frame swaps control back: not a puppet yet (pl0f T4 asserted at
        // cPlayerThink.cpp:1022 when it was driven).
        if (!NetPartner() || !NetAlive() || (s_remote.Latest().flags & game::kStateSpectating) || enhanced::coop::StorySpectating() ||
            s_spectateParked != nullptr)
            return false;
        auto players = Players();
        auto partner = players != nullptr ? players->mpPartner : nullptr;
        int own = Opt().character == PlayerCharacter::Billy ? 2 : Opt().character == PlayerCharacter::Rebecca ? 1 : 0;
        return partner == nullptr || own == 0 || CharacterOf(partner) != own;
    }

    ::game::scene::SceneInfo* SceneOf(const ::game::chara::uPlayerBase* unit)
    {
        return unit->mpScene;
    }

    // A damage or dying think state (2 / 3) on a unit that is no longer the AI's to run back to state 0.
    // Its damage states (pl_damage.inl, run by the player update 0x513570) go on without the enemy or
    // with the network's motions: the grab state 6 (0x4FD160) with grab phase 1 (0x50DFC0) looks the
    // unit's current motion (+0x4A4) up in its character's grab motion table (0x4F9700: 0xCCB788
    // Rebecca, 0xCCB7E0 Billy) and reads +8 of the result, NULL for any other motion (0x4FD370).
    void ResetDamageThink(::game::chara::uPlayerBase* unit, const char* why)
    {
        if (auto think = unit->mpThink)
        {
            int32_t state = think->mState;
            if (state == 2 || state == 3)
            {
                int32_t sub = think->mSub;
                think->setRoutine(0, 0, 0);
                enhanced::Log("coop: puppet think state %d/%d reset to 0 %s", state, sub, why);
            }
        }
    }

    // Hides the puppet while the remote player is in another room. It keeps its scene: a NULL
    // scene crashes the enemies, which compare getScene(player)->room for both players without a
    // NULL check (e.g. the zombie update at 0x421BFE). In the current room it is also moved far
    // below the floor every frame (DrivePuppet), so no enemy finds it near; in a room this PC no
    // longer shows (the partner stayed behind at a door, as in vanilla) it just stays there.
    void Park(::game::chara::uPlayerBase* unit, const char* why)
    {
        if (s_parkedByUs)
            return;
        char room[16];
        enhanced::FormatRoomCode(RoomOf(unit), room);
        unit->setModelVisible(kHideParked, false);
        s_fade.Reset();
        SetPuppetAlpha(unit, 1.0f);
        // A parked puppet in a damage or dying think state would run pl_damage.inl against an
        // enemy that has let go (null read at 0x4FD370): back to state 0.
        ResetDamageThink(unit, "for parking");
        s_parkPos[0] = unit->mPos[0];
        s_parkPos[1] = unit->mPos[1] - kParkDepth;
        s_parkPos[2] = unit->mPos[2];
        s_parkedByUs = true;
        s_parks++;
        enhanced::Log("coop: puppet parked in %s (hidden, flags 0x%08X): %s", room, unit->mFlags, why);
    }

    // Puts the puppet into the local player's scene at pos / yaw and shows it.
    void Unpark(::game::chara::uPlayerBase* unit, ::game::scene::SceneInfo* scene, const float* pos, float yaw, const char* why)
    {
        auto sceneInfo = ::game::scene::sSceneInfo::m_instance;
        if (sceneInfo == nullptr || scene == nullptr)
            return;
        auto oldScene = SceneOf(unit);
        if (oldScene != scene)
        {
            sceneInfo->entryChara(scene, unit);
            // The room the puppet stayed behind in is now empty here (e.g. after a warp into the
            // room the remote player is already in): tear it down like the transition does, or it
            // stays loaded, its units are never stored and the room hash keeps differing.
            if (oldScene != nullptr && (oldScene->mFlags & 1) != 0 && oldScene != sceneInfo->mpCurrent)
            {
                char old[16];
                enhanced::FormatRoomCode(oldScene->mRoom, old);
                enhanced::Log("coop: tearing down %s: the puppet left it and no player is in it", old);
                sceneInfo->sceneDelete(oldScene);
            }
        }
        unit->mPos[0] = pos[0];
        unit->mPos[1] = pos[1];
        unit->mPos[2] = pos[2];
        unit->setAngle(yaw);
        unit->setModelVisible(kHideSceneChange, true);
        unit->setModelVisible(kHideParked, true);
        // The remote player came into the room this player was already in: fade in (puppet_fade.h). This player's
        // own door or warp (it came in) fades its screen in anyway: shown at once.
        s_fade.Reset();
        bool fadeIn = NetDriven() && NowMs() - s_localArrivedMs >= 1000;
        if (fadeIn)
            s_fade.StartIn(NowMs());
        SetPuppetAlpha(unit, fadeIn ? 0.0f : 1.0f);
        s_parkedByUs = false;
        s_appliedMotion1 = 0xFFFF;
        s_appliedWeapon = 0xFFFFFFFF;
        s_unparks++;
        char room[16];
        enhanced::FormatRoomCode(RoomOf(unit), room);
        enhanced::Log("coop: puppet shown in %s at (%.1f, %.1f, %.1f) flags 0x%08X: %s", room, pos[0], pos[1], pos[2],
                     unit->mFlags, why);
    }

    // --- Camera zones (coop/unpark.h) ------------------------------------------------------------
    // 0x53F7A0 (kCheckCameraAtari): with the scene's cut at -1 it searches every camera zone for pos and
    // sets the cut to the nearest that holds it; returns whether it found one. Its `this` is unused.

    // Whether one of the scene's camera zones holds pos: 1 yes, 0 no, -1 can't tell (no camera
    // data, or the search faulted). The scene's cut is left as it was.
    int InCameraZone(::game::scene::SceneInfo* scene, const float* pos)
    {
        auto camera = ::game::collision::sEventCollision::m_instance;
        if (scene == nullptr || camera == nullptr || scene->mpCameraData == nullptr)
            return -1;
        int32_t saved = scene->mCut;
        float p[4] = {pos[0], pos[1], pos[2], 0.0f};
        int r = -1;
        enhanced::Guarded([&]
        {
            scene->mCut = -1;
            r = camera->checkCameraAtari(scene, p) ? 1 : 0;
        });
        scene->mCut = saved;
        return r;
    }

    // The cut of the scene's camera zone that holds pos, or -1.
    int32_t CameraCutAt(::game::scene::SceneInfo* scene, const float* pos)
    {
        auto camera = ::game::collision::sEventCollision::m_instance;
        if (scene == nullptr || camera == nullptr || scene->mpCameraData == nullptr)
            return -1;
        int32_t saved = scene->mCut, cut = -1;
        float p[4] = {pos[0], pos[1], pos[2], 0.0f};
        enhanced::Guarded([&]
        {
            scene->mCut = -1;
            if (camera->checkCameraAtari(scene, p))
                cut = scene->mCut;
        });
        scene->mCut = saved;
        return cut;
    }

    // The camera onto a unit's place, as CharChange2 does after a swap within a scene (0x569B36 / 0x569B8F): the cut
    // whose zone holds the place (the scene's cut, if its zone still does) is asked for through sRoomControl::mNextCut,
    // and the room's main phase changes the camera to it on its next frame. A bare checkCameraAtari only rewrites the
    // scene's cut: the camera stayed on the old cut, and its follow (which only answers a change of zone) didn't move
    // it until the character left the new cut's zone (the swap's wrong cut, session feedback 16 Dec 2026).
    const char* CharName(int c);
    int32_t FollowCameraTo(::game::chara::uPlayerBase* unit, const char* why)
    {
        auto rc = ::game::room::sRoomControl::m_instance;
        auto sceneInfo = ::game::scene::sSceneInfo::m_instance;
        auto camera = ::game::collision::sEventCollision::m_instance;
        auto scene = unit != nullptr ? SceneOf(unit) : nullptr;
        if (rc == nullptr || sceneInfo == nullptr || camera == nullptr || scene == nullptr || scene != sceneInfo->mpCurrent ||
            scene->mpCameraData == nullptr)
            return -1;
        int32_t before = scene->mCut;
        camera->checkCameraAtari(scene, unit->mPos);
        int32_t cut = scene->mCut;
        if (static_cast<uint32_t>(cut) >= enhanced::coop::unpark::kCameraCuts)
        {
            enhanced::Log("coop: camera: no camera zone holds %s's place (%.1f, %.1f, %.1f) (%s): the camera stays on cut %d",
                         CharName(CharacterOf(unit)), unit->mPos[0], unit->mPos[1], unit->mPos[2], why, static_cast<int>(before));
            return -1;
        }
        rc->mNextCut = cut;
        enhanced::Log("coop: camera: cut %d asked for at %s's place (%.1f, %.1f, %.1f) (%s; the scene's cut was %d)", static_cast<int>(cut),
                     CharName(CharacterOf(unit)), unit->mPos[0], unit->mPos[1], unit->mPos[2], why, static_cast<int>(before));
        return cut;
    }

    // A demo's end (cRoomPhaseEventDemo_update 0x6081C0, state 2) back in the controlled unit's scene
    // sets the cut that 0x53F7A0 found at its position, without checking that it found one: with the
    // unit outside every camera zone the cut is -1 and 0x618C10 asserts (tsl/array.h:50 at 0x618C94,
    // the Demo 26 crash on the guest). Both of its calls go through this hook, which only changes a cut
    // the game would assert on: to the cut at the partner's position, else 0.
    constexpr uintptr_t kChangeCamera = 0x618C10; // __thiscall(sSceneInfo*, u32 cut, bool), ret 8
    constexpr uintptr_t kDemoEndCutCallSites[] = {0x608596, 0x60864F};

    void __fastcall Hook_DemoEndCameraCut(::game::scene::sSceneInfo* sceneInfo, void* /*edx*/, uint32_t cut, uint32_t flag)
    {
        if (cut >= enhanced::coop::unpark::kCameraCuts)
        {
            int32_t otherCut = -1;
            enhanced::Guarded([&]
            {
                auto scene = sceneInfo->mpCurrent;
                auto players = Players();
                auto partner = players != nullptr ? players->mpPartner : nullptr;
                if (scene != nullptr && partner != nullptr && SceneOf(partner) == scene)
                    otherCut = CameraCutAt(scene, partner->mPos);
                uint32_t safe = enhanced::coop::unpark::SafeCameraCut(cut, otherCut);
                auto ctrl = players != nullptr ? players->mpControlled : nullptr;
                enhanced::Log("coop: camera: a demo's end found no camera zone at the controlled unit (%.1f, %.1f, %.1f): cut %d (%s) instead of %d",
                             ctrl != nullptr ? ctrl->mPos[0] : 0.0f, ctrl != nullptr ? ctrl->mPos[1] : 0.0f,
                             ctrl != nullptr ? ctrl->mPos[2] : 0.0f, static_cast<int>(safe),
                             otherCut >= 0 ? "the partner's" : "the first", static_cast<int>(cut));
                if (scene != nullptr)
                    scene->mCut = static_cast<int32_t>(safe);
                cut = safe;
            });
            if (cut >= enhanced::coop::unpark::kCameraCuts)
                cut = 0;
        }
        sceneInfo->changeCamera(cut, flag);
    }

    // The room's start (0x60E290, called only at 0x60E0DF) takes the current scene's cut (+0x10) once
    // and passes it to 0x413540, 0x618C10 and 0x626630; 0x618C10 asserts on a cut outside the scene's
    // 20 (the tsl/array.h:50 at 0x618C94 as at a demo's end). It was -1 on the guest after a mid-game
    // join during a grab: the host's record put the guest's Billy where the grab held him, (3169, 222)
    // at tr1e's west end, in no camera zone. (Before the players' nodes were put right, the record
    // spawned no Billy, and the camera followed Rebecca.) A cut the game would assert on becomes the
    // cut at the controlled unit's position, else at the partner's, else 0, before the call.
    constexpr uintptr_t kLoadCutAfter = 0x60E290, kLoadCutAfterCall = 0x60E0DF; // sRoomControl::loadCutAfter

    uint32_t __fastcall Hook_LoadCutAfter(::game::room::sRoomControl* roomControl)
    {
        enhanced::Guarded([&]
        {
            auto sceneInfo = ::game::scene::sSceneInfo::m_instance;
            auto scene = sceneInfo != nullptr ? sceneInfo->mpCurrent : nullptr;
            if (scene == nullptr)
                return;
            int32_t cut = scene->mCut;
            if (static_cast<uint32_t>(cut) < enhanced::coop::unpark::kCameraCuts)
                return;
            auto players = Players();
            auto ctrl = players != nullptr ? players->mpControlled : nullptr;
            auto partner = players != nullptr ? players->mpPartner : nullptr;
            int32_t found = -1;
            const char* whose = "the first";
            if (ctrl != nullptr && SceneOf(ctrl) == scene)
            {
                found = CameraCutAt(scene, ctrl->mPos);
                whose = "the controlled unit's";
            }
            if (found < 0 && partner != nullptr && SceneOf(partner) == scene)
            {
                found = CameraCutAt(scene, partner->mPos);
                whose = "the partner's";
            }
            uint32_t safe = enhanced::coop::unpark::SafeCameraCut(static_cast<uint32_t>(cut), found);
            scene->mCut = static_cast<int32_t>(safe);
            enhanced::Log("coop: camera: the room starts with no camera zone at the controlled unit (%.1f, %.1f, %.1f): cut %d (%s) instead of %d",
                         ctrl != nullptr ? ctrl->mPos[0] : 0.0f, ctrl != nullptr ? ctrl->mPos[1] : 0.0f,
                         ctrl != nullptr ? ctrl->mPos[2] : 0.0f, static_cast<int>(safe), found >= 0 ? whose : "the first",
                         static_cast<int>(cut));
        });
        return roomControl->loadCutAfter();
    }

    bool AwaySpectating(); // this player is away (spectate.h Away, below): following the other player, or on its way back

    void FillState(const ::game::chara::uPlayerBase* unit, game::PlayerState& st)
    {
        st.character = static_cast<uint8_t>(CharacterOf(unit));
        // M6: a spectator's controlled unit is the other player's character; the state still says
        // who we are (the peer drops states of its own character) and that we spectate.
        bool spectating = enhanced::coop::StorySpectating();
        if (spectating)
            st.character = static_cast<uint8_t>(Opt().character == PlayerCharacter::Billy ? 2 : 1);
        if (!spectating && st.character != 0)
            if (auto costumes = ::game::costume::sPlayerCostume::m_instance)
                if (auto costume = costumes->getCurrentCostume(st.character == 1 ? 1u : 5u))
                    st.costume = costume->mId;
        st.frame = s_frameCounter;
        st.timeMs = NowMs();
        auto scene = unit->mpScene;
        st.room = scene != nullptr ? scene->mRoom : -1;
        st.cameraCut = scene != nullptr ? scene->mCut : -1;
        st.listRoom = scene != nullptr ? scene->mBaseRoom : -1;
        if (st.cameraCut >= 0 && st.cameraCut < ::game::scene::SceneInfo::kCutCount)
        {
            int floor = scene->mCuts[st.cameraCut].mMapFloor;
            if (floor >= 0 && floor < ::game::gui::uMapManager::kFloors)
                st.mapFloor = static_cast<uint8_t>(floor);
        }
        // A player a script attached to a room object (PlayerAddChild: a lift, bt02 T6, pl01 T7, pl0c T4) keeps its position
        // relative to the object (0x56D510 subtracts the object's): the other PC gets the world position.
        auto parent = unit->mpParent;
        for (int i = 0; i < 3; i++)
        {
            st.pos[i] = unit->mPos[i] + (parent != nullptr ? parent->mPos[i] : 0.0f);
            st.origin[i] = scene != nullptr ? scene->mOrigin[i] : 0.0f;
        }
        st.yaw = YawOf(unit);
        st.motion0 = unit->mMotion0;
        st.motion1 = unit->mMotion1;
        st.frame0 = unit->mFrame0;
        st.frame1 = unit->mFrame1;
        st.speed0 = unit->mSpeed0;
        st.weapon = unit->mWeapon;
        int32_t hp = unit->mLife;
        st.hp = static_cast<int16_t>(hp < -32768 ? -32768 : hp > 32767 ? 32767 : hp);
        st.maxHp = static_cast<int16_t>(st.character == 2 ? 250 : 150);
        st.status = unit->mStatus;
        st.condition = static_cast<uint8_t>(unit->mCondition);
        st.aimDir = static_cast<uint8_t>(unit->mAimDir);
        auto think = unit->mpThink;
        if (think != nullptr)
        {
            st.thinkState = static_cast<uint8_t>(think->mState);
            st.thinkSub = static_cast<uint8_t>(think->mSub);
        }
        st.flags = 0;
        if (s_playableThisFrame)
            st.flags |= game::kStatePlayable;
        if (st.thinkState == 1)
            st.flags |= game::kStateAiming;
        if (st.thinkState == 2)
            st.flags |= game::kStateDamage;
        if (st.thinkState == 3 || hp <= 0)
            st.flags |= game::kStateDying;
        if (st.status & 1)
            st.flags |= game::kStatePoisoned;
        if (spectating)
            st.flags |= game::kStateSpectating;
        if (spectating && AwaySpectating())
            st.flags |= game::kStateAway; // our own character is parked where we left it: the other PC hides it, no AI
        if (auto pad = ::game::pad::sGamePad::mpInstance; pad != nullptr && pad->mPadInput != 0)
            st.flags |= game::kStatePadInput;
        // The pause modes stop this PC's characters (a menu, a message, a door, the pause menu): a spectator of ours
        // stops its own with them (spectate.h). A spectator's own hold (holdLine) isn't in mNoMoveLines: no echo.
        using ::game::unit::sGameUnit;
        if (auto gu = sGameUnit::mpInstance; gu != nullptr && gu->lineStopped(sGameUnit::kCharaLine))
            st.flags |= game::kStateFrozen;
        int doorRoom = -1, doorEntry = 0, doorModel = 0, doorDir = 0;
        if (enhanced::DoorInProgress(doorRoom, doorEntry, doorModel, doorDir) && doorRoom >= 0 && doorRoom < 0x7FFF)
        {
            st.flags |= game::kStateDoor;
            st.doorRoom = static_cast<int16_t>(doorRoom);
            st.doorEntry = static_cast<uint8_t>(doorEntry);
            st.doorModel = static_cast<uint8_t>(doorModel);
            st.doorDir = static_cast<uint8_t>(doorDir);
        }
        if (s_swapHold.Requesting())
            st.flags |= game::kStateSwapWant;
        st.struggles = s_localStruggles;
    }

    void SendState()
    {
        if (net::GetState() != net::State::Connected)
            return;
        uint32_t now = NowMs();
        uint32_t interval = 1000u / static_cast<uint32_t>(Opt().sendHz);
        // Frames come every ~16.7 ms: allow 2 ms early so 30 Hz is every second frame.
        if (now - s_lastSendMs + 2 < interval)
            return;
        game::PlayerState st;
        bool ok = enhanced::Guarded([&]
        {
            auto players = Players();
            auto local = players != nullptr ? players->mpControlled : nullptr;
            if (local == nullptr || SceneOf(local) == nullptr)
            {
                st.room = -2;
                return;
            }
            FillState(local, st);
        });
        if (!ok || st.room == -2)
            return;
        uint8_t buf[game::kPlayerStateSize];
        size_t n = game::EncodePlayerState(st, buf, sizeof(buf));
        if (n != 0 && net::SendUnreliable(game::kMsgPlayerState, buf, n))
        {
            s_lastSendMs = now;
            s_sent++;
        }
    }

    struct CostumeLoad
    {
        const ::game::chara::uPlayerBase* unit = nullptr;
        const ::game::scene::SceneInfo* scene = nullptr;
        uint32_t weapon = 0;
        uint8_t costume = game::kUnknownCostume;
        bool operator==(const CostumeLoad&) const = default;
    };
    CostumeLoad s_costumeLoads[2];
    uint8_t s_testCostume = game::kUnknownCostume;

    bool UpdateCostume(::game::chara::sPlayer* players, ::game::chara::uPlayerBase* unit, uint8_t costume)
    {
        int character = CharacterOf(unit);
        auto scene = SceneOf(unit);
        auto costumes = ::game::costume::sPlayerCostume::m_instance;
        auto resources = ::game::chara::sGameChara::m_instance;
        auto flags = ::game::flag::sFlagManager::m_instance;
        if (costumes == nullptr || resources == nullptr || character == 0 || scene == nullptr ||
            (flags != nullptr && flags->mLoadState != 0))
            return false;
        uint32_t charaId = unit->getCharaID();
        auto current = costumes->getCurrentCostume(charaId);
        if (current == nullptr)
            return false;
        auto& pending = s_costumeLoads[character - 1];
        if (current->mId == costume && (pending.costume != costume || pending.unit != unit))
        {
            pending = {};
            return true;
        }
        if (current->mId != costume && !costumes->setCostume(charaId, costume))
        {
            // Not registered here: a DLC outfit registers only when this PC's Steam account owns it.
            static uint8_t s_missing[2] = {game::kUnknownCostume, game::kUnknownCostume};
            if (unit == players->mpControlled)
                enhanced::Log("coop: test: outfit %u is unavailable for character %u", costume, charaId);
            else if (s_missing[character - 1] != costume)
            {
                s_missing[character - 1] = costume;
                enhanced::Log("coop: the other player's %s wears outfit %u, which isn't registered here (not owned here?): %s keeps outfit %u",
                    character == 1 ? "Rebecca" : "Billy", costume, character == 1 ? "she" : "he", current->mId);
            }
            return true;
        }
        CostumeLoad next{unit, scene, unit->getWeaponNo(), costume};
        if (pending != next)
        {
            resources->preLoad(static_cast<int>(charaId), next.weapon, scene);
            pending = next;
        }
        if (!resources->isLoadEnd())
            return false;
        auto before = unit->mpModel;
        players->changePlayerCostume(character - 1);
        pending = {};
        enhanced::Log("coop: %s costume %u applied (model %p -> %p)", character == 1 ? "Rebecca" : "Billy", costume, before, unit->mpModel);
        return true;
    }

    void UpdateCostumes()
    {
        if (!s_playableThisFrame || !enhanced::coop::SyncActive() || enhanced::coop::StorySpectating())
            return;
        auto players = Players();
        if (players == nullptr)
            return;
        if (s_testCostume != game::kUnknownCostume && UpdateCostume(players, players->mpControlled, s_testCostume))
            s_testCostume = game::kUnknownCostume;
        if (NetAlive())
        {
            const auto& peer = s_remote.Latest();
            if (peer.costume != game::kUnknownCostume && (peer.flags & game::kStateSpectating) == 0 &&
                CharacterOf(players->mpPartner) == peer.character)
                UpdateCostume(players, players->mpPartner, peer.costume);
        }
    }

    void UpdatePartnerMarker()
    {
        using ::game::gui::uMapManager;
        using ::game::scene::sSceneInfo;
        auto menu = ::game::gui::sSubMenu::m_instance;
        auto map = menu != nullptr ? menu->mpMap : nullptr;
        // The marker is checked against the game's once per opening (or floor): reset while the map isn't open.
        static int s_markerFloor = -1;
        if (map == nullptr || map->mState != 5 || map->mpCommon == nullptr || !NetAlive())
        {
            s_markerFloor = -1;
            return;
        }
        game::PlayerState peer;
        if (!s_remote.Sample(NowMs(), static_cast<uint32_t>(Opt().interpDelayMs), peer))
            return;
        auto marker = peer.character == 1 ? map->mpCommon->mpRebecca : map->mpCommon->mpBilly;
        if (marker == nullptr)
            return;
        const auto& latest = s_remote.Latest();
        if ((latest.flags & (game::kStateSpectating | game::kStateDoor)) != 0 || peer.listRoom < 0 ||
            peer.listRoom >= static_cast<int>(enhanced::coop::sync::kRoomCount) || peer.room < 0 ||
            peer.room >= static_cast<int>(enhanced::coop::sync::kRoomCount) || peer.mapFloor != map->mFloor)
        {
            marker->setVisible(false);
            return;
        }
        int stage = sSceneInfo::getStageNo(static_cast<uint32_t>(peer.room));
        int room = sSceneInfo::getRoomNo(static_cast<uint32_t>(peer.listRoom));
        int floor = peer.mapFloor;
        if (stage != map->mStage || stage < 0 || stage >= uMapManager::kStages || floor >= uMapManager::kFloors ||
            room < 0 || (stage == 0 && floor != 11 && room >= 18 && room != 25))
        {
            marker->setVisible(false);
            return;
        }
        auto atlas = uMapManager::sFloors[stage][floor];
        if (atlas == nullptr)
            return;
        float x, y;
        map->getRoomOffset(static_cast<uint16_t>(stage), floor, room, &x, &y);
        x += atlas->mOriginX;
        y += atlas->mOriginY + 240.0f;
        map->setPlayerItemHosei(stage, floor, room, &x, &y);
        // Same room-relative projection and GUI origin as uGUIMapCommon::onChangeFloor.
        float dx = (peer.pos[0] - peer.origin[0]) * 0.07f;
        float dz = (peer.pos[2] - peer.origin[2]) * 0.07f;
        bool rotated = (map->mRotatedAxes & 2) != 0;
        x += rotated ? dz : dx;
        y += rotated ? 60.0f - dx : dz;
        x = x * 1.5f + 163.0f;
        y = y * 1.5f - 357.0f;
        if (!std::isfinite(x) || !std::isfinite(y))
            return;
        float degrees = 180.0f - peer.yaw * 180.0f / game::kPi + (rotated ? 90.0f : 0.0f);
        // Once per opening (or floor): where the game put the marker from the partner unit, before ours replaces it.
        if (s_markerFloor != map->mFloor)
        {
            s_markerFloor = map->mFloor;
            enhanced::Log("coop: map: %s's marker on floor %d: the game's (%.1f, %.1f) rot %.1f, ours (%.1f, %.1f) rot %.1f",
                peer.character == 1 ? "Rebecca" : "Billy", floor, marker->mPositionX, marker->mPositionY,
                marker->mRotateZ * 180.0f / game::kPi, x, y, degrees);
        }
        marker->setPositionX(x);
        marker->setPositionY(y);
        marker->setRotateZ(degrees);
        marker->setVisible(true);
    }

    void ReceiveMessages()
    {
        if (net::GetState() == net::State::Off)
            return;
        if (s_remoteConnection != net::ConnectionCount())
        {
            s_remote.Reset();
            s_struggleRelay.Reset();
            s_remoteConnection = net::ConnectionCount();
            enhanced::Log("coop: connection %u: remote state buffer reset", static_cast<unsigned>(s_remoteConnection));
        }
        uint16_t type;
        static std::vector<uint8_t> payload;
        while (net::Receive(type, payload))
        {
            if (type != game::kMsgPlayerState)
            {
                enhanced::coop::SyncQueueMessage(type, payload);
                continue;
            }
            game::PlayerState st;
            if (!game::DecodePlayerState(payload.data(), payload.size(), st))
            {
                s_rejected++;
                continue;
            }
            // The puppet is the other character: a state of ours (both PCs on one character)
            // would drive the partner with the wrong model's motions.
            if (Opt().character != PlayerCharacter::Keep &&
                st.character != (Opt().character == PlayerCharacter::Billy ? 1 : 2))
            {
                if (s_rejected++ % 300 == 0)
                    enhanced::Log("coop: PlayerState of character %u dropped: the puppet is the other one", st.character);
                continue;
            }
            uint32_t now = NowMs();
            if (s_remote.Push(st, now))
            {
                s_received++;
                s_lastRecvMs = now;
                s_struggleRelay.OnRemote(st.struggles, (st.flags & (game::kStateDamage | game::kStateDying)) != 0, now);
            }
            else
                s_rejected++;
        }
    }

    const char* CharName(int c)
    {
        return c == 2 ? "Billy" : c == 1 ? "Rebecca" : "?";
    }

    bool WatchingOther();       // the switch-character button shows the other player (spectate.h, below)
    bool SpectatorStopped();    // this spectator's characters stop with the other player's

    void UpdateStatus(bool overlay)
    {
        const auto& cfg = enhanced::coop::GetConfig();
        char line[160];
        const char* role = cfg.role == net::Role::Host ? "host" : "guest";
        auto state = net::GetState();
        if (state == net::State::Connected)
        {
            char where[48] = "no data";
            if (s_remote.Count() > 0)
            {
                const auto& st = s_remote.Latest();
                char room[16];
                enhanced::FormatRoomCode(st.room, room);
                bool here = false;
                enhanced::Guarded([&]
                {
                    auto players = Players();
                    auto local = players != nullptr ? players->mpControlled : nullptr;
                    here = local != nullptr && RoomOf(local) == st.room;
                });
                // A spectating player's state is the watched character's room (its own character is out
                // of play): "Rebecca dm0b (here)" during Billy's basement run said she was by him.
                if (st.flags & game::kStateSpectating)
                    std::snprintf(where, sizeof(where), "%s spectates", CharName(st.character));
                else
                    std::snprintf(where, sizeof(where), "%s%s %s%s%s", WatchingOther() ? "watching " : "", CharName(st.character), room,
                                  here ? " (here)" : "", SpectatorStopped() ? " stopped" : "");
            }
            const char* sync = enhanced::coop::SyncStatus();
            const char* story = enhanced::coop::StoryStatus();
            bool spectating = enhanced::coop::StorySpectating() || (s_remote.Count() > 0 && (s_remote.Latest().flags & game::kStateSpectating));
            // The overlay shows 64 columns: the story state (spectating, holding for an event) first.
            // A simulated bad network (impair.h) marks the round trip with '*'.
            std::snprintf(line, sizeof(line), "co-op %s | %.0fms%s | %s%s%s%s%s%s", role, net::RttMs(), enhanced::coop::NetDebugText()[0] ? "*" : "",
                          story, story[0] ? " | " : "", where,
                          NetDriven() || spectating ? "" : " | AI", sync[0] ? " | " : "", sync);
        }
        else
            std::snprintf(line, sizeof(line), "co-op %s | %s | partner: AI", role, net::StateText());
        std::memcpy(EnhancedDebugState.status, line, sizeof(EnhancedDebugState.status));
        EnhancedDebugState.status[sizeof(EnhancedDebugState.status) - 1] = '\0';
        if (overlay)
            enhanced::debugdraw::SetStatus(line);
    }

    // EnhancedDebugState (debug_state.h), every frame; the status line every 10 frames (UpdateStatus).
    void UpdateDebugState()
    {
        auto& d = EnhancedDebugState;
        d.frame = s_frameCounter;
        d.netState = static_cast<int32_t>(net::GetState());
        d.connections = net::ConnectionCount();
        d.rttMs = net::RttMs();
        d.joinState = enhanced::coop::SyncJoinState();
        d.newGame = enhanced::coop::SyncNewGameState();
        int on = 0, spectating = 0, stage = 0, kind = 0, id = 0;
        enhanced::coop::StoryDebugFill(on, spectating, stage, kind, id);
        d.storyOn = on;
        d.spectating = spectating;
        d.barrierStage = stage;
        d.eventKind = kind;
        d.eventId = id;
        d.menuState = s_menuPause.Menu() == enhanced::coop::menu::Kind::None ? 0
                      : s_menuPause.Latched() != enhanced::coop::menu::Interrupt::None ? 3
                      : s_menuPause.Paused() ? 1 : 2;
        d.enemyInbox = static_cast<int32_t>(enhanced::coop::EnemyInboxCount());
    }

    void LogStats(uint32_t now)
    {
        float secs = (now - s_statSince) / 1000.0f;
        s_sendRate = s_sent / secs;
        s_recvRate = s_received / secs;
        if (Opt().netLog)
        {
            char room[16] = "-";
            if (s_remote.Count() > 0)
                enhanced::FormatRoomCode(s_remote.Latest().room, room);
            enhanced::Log("coop: net %s rtt %.1f ms lost %u | sent %u (%.1f/s) received %u (%.1f/s) rejected %u | "
                         "remote %s | driven %d parks %u unparks %u motion sets %u resyncs %u speed sets %u",
                         net::StateText(), net::RttMs(), static_cast<unsigned>(net::PacketsLost()), s_sent, s_sendRate,
                         s_received, s_recvRate, s_rejected, room, NetDriven() ? 1 : 0, s_parks, s_unparks,
                         s_motionSets, s_resyncs, s_speedSets);
        }
        s_sent = s_received = s_rejected = 0;
        s_statSince = now;
    }

    // Once a minute: frame time, the process's memory and every co-op queue, so a long session shows
    // leaks, growing queues and hitches.
    void FrameTick(uint32_t now)
    {
        LARGE_INTEGER c{};
        QueryPerformanceCounter(&c);
        uint64_t qpc = static_cast<uint64_t>(c.QuadPart);
        if (s_frameLastQpc != 0)
        {
            double ms = static_cast<double>(qpc - s_frameLastQpc) * 1000.0 / static_cast<double>(s_qpcFreq.QuadPart);
            s_frameSumMs += ms;
            s_frameMaxMs = ms > s_frameMaxMs ? ms : s_frameMaxMs;
            s_frames++;
            if (ms > 50.0)
                s_frameHitches++;
        }
        s_frameLastQpc = qpc;
        if (s_healthSince == 0)
            s_healthSince = now;
        if (now - s_healthSince < 60000)
            return;
        s_healthSince = now;
        PROCESS_MEMORY_COUNTERS_EX mem{};
        mem.cb = sizeof(mem);
        K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem));
        DWORD handles = 0;
        GetProcessHandleCount(GetCurrentProcess(), &handles);
        auto t = net::GetStats();
        char sync[96], enemy[160], story[160], sim[48];
        enhanced::coop::SyncHealth(sync, sizeof(sync));
        enhanced::coop::EnemyHealth(enemy, sizeof(enemy));
        enhanced::coop::StoryHealth(story, sizeof(story));
        net::FormatImpairment(net::GetImpairment(), sim, sizeof(sim));
        enhanced::Log("coop: health: frames %u avg %.1f ms max %.0f ms >50ms %u | private %zu MB handles %lu | "
                     "net in %zu (peak %zu, drops %u/%u/%u) out %zu (peak %zu) | %s | %s | %s%s%s "
                     "(sent %llu lost %llu cut %llu queued %zu peak %zu)",
                     s_frames, s_frames ? s_frameSumMs / s_frames : 0.0, s_frameMaxMs, s_frameHitches,
                     static_cast<size_t>(mem.PrivateUsage >> 20), static_cast<unsigned long>(handles), t.inboxCount,
                     t.inboxPeak, static_cast<unsigned>(t.inbox.droppedStale), static_cast<unsigned>(t.inbox.droppedUnreliable),
                     static_cast<unsigned>(t.inbox.overflows), t.outboxCount, t.outboxPeak, sync, enemy, story,
                     sim[0] ? " | sim " : " | sim off", sim, static_cast<unsigned long long>(t.impair.sent),
                     static_cast<unsigned long long>(t.impair.dropped), static_cast<unsigned long long>(t.impair.cut),
                     t.impair.queued, t.impair.queuedPeak);
        s_frameSumMs = s_frameMaxMs = 0.0;
        s_frames = s_frameHitches = 0;
    }

    // --- The players' push-out (player_push.h) --------------------------------------------------
    // The chara push-out 0x528760 (bool __thiscall(unit, vec4* move), ret 4) has one call, in the
    // collision move 0x526DB0; so has the put-back overlap test 0x521D20 (__thiscall(unit, shape),
    // result in al) that runs after the stage collision.
    constexpr uintptr_t kPushOutCall = 0x527A53;
    constexpr uintptr_t kPushOut = 0x528760;
    constexpr uintptr_t kCheckObjAtariCall = 0x5285E8;
    constexpr uintptr_t kCheckObjAtari = 0x521D20;
    constexpr int kShapeCount = 20;                  // uCharaBase::mShapes
    enhanced::coop::push::Policy s_push;
    float s_pushMove[2];                             // the local player's own move, last push-out
    int s_pushRoom = -1, s_pushRemoteRoom = -1;      // the rooms the two players are in, and since when (who came in last)
    uint32_t s_pushRoomMs, s_pushRemoteRoomMs;
    bool s_pushPresent;                              // the puppet was here last frame

    // The network drives `unit` as the partner puppet (its position is written every frame).
    bool IsDrivenPuppet(const ::game::chara::uPlayerBase* unit)
    {
        if (!s_driven || unit == nullptr || !NetPartner() || enhanced::coop::StorySpectating())
            return false;
        auto players = Players();
        return players != nullptr && players->mpPartner == unit;
    }

    float HitRadius(const ::game::chara::uPlayerBase* unit)
    {
        float r = 0.0f;
        for (int i = 0; i < kShapeCount; ++i)
        {
            const auto& shape = unit->mShapes[i];
            if (shape.mpOwner == unit)
            {
                float v = shape.mRadius;
                r = v > r && v < 1000.0f ? v : r;
            }
        }
        return r;
    }

    bool __fastcall Hook_PushOut(::game::chara::uPlayerBase* unit, void* /*edx*/, float* move)
    {
        // The puppet's own push-out: its position comes from the network, a push would only make it
        // jitter (and with the controlled player it takes the whole overlap).
        if (IsDrivenPuppet(unit))
            return false;
        auto players = Players();
        if (move == nullptr || !s_driven || players == nullptr || players->mpControlled != unit)
            return unit->pushOut(move);
        s_pushMove[0] = move[0];
        s_pushMove[1] = move[2];
        bool pushed = unit->pushOut(move);
        if (s_push.Current() == enhanced::coop::push::Mode::GiveWay)
        {
            // Stepping away from the puppet, through the stage collision that follows.
            auto main = ::mt::sMain::mpInstance;
            float delta = main != nullptr ? main->mDelta : 1.0f;
            delta = delta > 0.0f && delta < 4.0f ? delta : 1.0f;
            move[0] += s_push.Step()[0] * delta;
            move[2] += s_push.Step()[1] * delta;
            pushed = true;
        }
        return pushed;
    }

    uint32_t __fastcall Hook_CheckObjAtari(::game::chara::uPlayerBase* unit, void* /*edx*/, void* shape)
    {
        // The put-back after the stage collision: not for the puppet (its position is the remote's).
        if (IsDrivenPuppet(unit))
            return 0;
        return unit->checkObjAtari(shape);
    }

    // Every driven frame (DrivePuppet): whether the puppet is solid for the local player.
    void UpdatePlayerPush(::game::chara::uPlayerBase* puppet, bool present, const game::PlayerState& remote)
    {
        auto players = Players();
        auto local = players != nullptr ? players->mpControlled : nullptr;
        if (local == nullptr || local == puppet)
            return;
        uint32_t now = NowMs();
        int room = RoomOf(local);
        if (room != s_pushRoom)
        {
            s_pushRoom = room;
            s_pushRoomMs = now;
        }
        if (remote.room != s_pushRemoteRoom)
        {
            s_pushRemoteRoom = remote.room;
            s_pushRemoteRoomMs = now;
        }
        uint32_t bits = puppet->mCollision;
        enhanced::coop::push::Frame f;
        f.present = present && SceneOf(local) != nullptr && SceneOf(local) == SceneOf(puppet);
        f.nowMs = now;
        if (f.present)
        {
            f.local[0] = local->mPos[0];
            f.local[1] = local->mPos[2];
            f.puppet[0] = puppet->mPos[0];
            f.puppet[1] = puppet->mPos[2];
            f.localYaw = YawOf(local);
            float contact = HitRadius(local) + HitRadius(puppet);
            f.contact = contact > 1.0f ? contact : 50.0f;
            f.move[0] = s_pushMove[0];
            f.move[1] = s_pushMove[1];
            // Through a door (or a warp) onto the other player: whoever came into the room last.
            f.localArrived = !s_pushPresent && static_cast<int32_t>(s_pushRoomMs - s_pushRemoteRoomMs) >= 0;
            // Grabbed or hit: this player's own damage and grab states (+0x16EC 0x100/0x200, think
            // states 2 and 3), and the other player's from its state. Not the puppet's own bits: they follow
            // that state (puppet_held.h), but also hold for a local hit the state hasn't shown yet.
            auto think = local->mpThink;
            int32_t thinkState = think != nullptr ? think->mState : 0;
            f.held = (local->mCollision & kCollisionHeld) != 0 || thinkState == 2 || thinkState == 3 ||
                     (remote.flags & (game::kStateDamage | game::kStateDying)) != 0;
        }
        s_pushMove[0] = s_pushMove[1] = 0.0f;
        s_pushPresent = f.present;
        auto before = s_push.Current();
        auto mode = s_push.Update(f);
        if (mode != before)
        {
            float dx = f.local[0] - f.puppet[0], dz = f.local[1] - f.puppet[1];
            enhanced::Log("coop: puppet %s (%s), %.0f apart (contact %.0f)", enhanced::coop::push::ModeText(mode),
                         enhanced::coop::push::WhyText(s_push.LastWhy()), std::sqrt(dx * dx + dz * dz), f.contact);
        }
        bool solid = mode == enhanced::coop::push::Mode::Solid;
        if (solid && (bits & 1))
            puppet->offCommonFlag(1);
        else if (!solid && !(bits & 1))
            puppet->onCommonFlag(1);
    }

    // --- Weapons worn from the network, loaded first as the inventory's are (weapon_load.h) ---------------------------
    enhanced::coop::WeaponLoad s_puppetLoad, s_specLoad, s_localLoad;
    ::game::chara::uPlayerBase* s_localLoadUnit; // the unit s_localLoad wears its weapon on (a swap's, a test's)
    const char* s_localLoadWho = "local";
    bool s_localLoadAsInventory; // s_localLoad's wear ends as the inventory's Equip does (a test's)

    void LogWorn(::game::chara::uPlayerBase* unit, uint32_t weapon, uint32_t frames, bool late, const char* who)
    {
        using ::game::chara::uPlayerBase;
        auto model = unit->mpWeaponModel;
        void* provider = model != nullptr ? model->getEffectProvider() : nullptr;
        const auto& none = ::game::effect::sGameEffect::nullHandle;
        bool lit = unit->mFireBottle.mId != none.mId || unit->mFireBottle.mSerial != none.mSerial;
        enhanced::Log("coop: %s: weapon %u worn after %u frames%s: weapon unit 0x%08X effect provider 0x%08X%s", who, weapon, frames,
                      late ? " (its resource still not loaded: worn anyway)" : " (its resource loaded)",
                      static_cast<unsigned>(reinterpret_cast<uintptr_t>(model)), static_cast<unsigned>(reinterpret_cast<uintptr_t>(provider)),
                      weapon == uPlayerBase::kWeaponMolotov ? (lit ? ", the bottle's flame lit" : ", the bottle's flame NOT lit") : "");
    }

    // Wears weapon now. asInventory: as the inventory's Equip ends (applyPlayerStatus 0x5D7720: equipWeapon, then for a
    // weapon dispWeapon and resetWeaponAnim), for our own player.
    void Wear(::game::chara::uPlayerBase* unit, uint32_t weapon, bool asInventory)
    {
        unit->equipWeapon(weapon);
        if (asInventory && weapon != 0)
        {
            unit->dispWeapon();
            unit->resetWeaponAnim();
        }
    }

    // A frame of a wear that waits: equips once sGameChara has loaded it.
    void TickWear(enhanced::coop::WeaponLoad& load, ::game::chara::uPlayerBase* unit, const char* who, bool asInventory = false)
    {
        using Step = enhanced::coop::WeaponLoad::Step;
        uint32_t weapon = 0, frames = 0;
        Step step = load.Tick(
            [] {
                auto chara = ::game::chara::sGameChara::m_instance;
                return chara != nullptr && chara->isLoadEnd();
            },
            weapon, frames);
        if (step != Step::Wear && step != Step::WearLate)
            return;
        Wear(unit, weapon, asInventory);
        LogWorn(unit, weapon, frames, step == Step::WearLate, who);
    }

    // Wears weapon on unit the inventory's way: its resource preloaded for the unit's scene, worn once loaded (now if
    // it already is, else in a later TickWear).
    void WearLoaded(enhanced::coop::WeaponLoad& load, ::game::chara::uPlayerBase* unit, uint32_t weapon, const char* who,
                    bool asInventory = false)
    {
        auto chara = ::game::chara::sGameChara::m_instance;
        auto scene = unit->getScene();
        if (chara == nullptr || scene == nullptr)
        {
            load.Cancel();
            Wear(unit, weapon, asInventory);
            return;
        }
        chara->preLoad(::game::chara::uPlayerBase::kWeaponCharaType, weapon, scene);
        load.Start(weapon);
        TickWear(load, unit, who, asInventory);
    }

    // The molotov's flame on a unit driven from the network (the puppet, the spectated player). A player's own think keeps
    // it: dispWeapon (0x50D670, from notifyActionChange 0x4FA5EA) and the throw's relight (0x504462) call equipFireBottle.
    // A puppet doesn't run those, so its flame, lit in the room it was in, died with that room's scene (a door or warp:
    // the effect stays in the old scene, which goes) and nothing lit it again. So while the bottle is in the hand and
    // shown, equipFireBottle runs every frame, as the game's relight: it lights a dead flame and moves a live one to the
    // bottle's scene (a spawn only when dead). Not while the throw hides the bottle (hideWeapon: the throw's own relight
    // comes later), a wear waits, the unit is hidden or the bottle has no effect provider (nothing to light).
    uint32_t s_flameRelights;
    void KeepMolotovFlame(::game::chara::uPlayerBase* unit, const enhanced::coop::WeaponLoad& load, bool shown, const char* who)
    {
        using ::game::chara::uPlayerBase;
        auto bottle = unit->mpWeaponModel;
        if (!shown || unit->mWeapon != uPlayerBase::kWeaponMolotov || bottle == nullptr || load.Waiting() ||
            (bottle->mModelHide & (1u << uPlayerBase::kWeaponHideReason)) != 0 || ::game::effect::sGameEffect::m_instance == nullptr ||
            bottle->getEffectProvider() == nullptr)
            return;
        auto before = unit->mFireBottle;
        unit->equipFireBottle();
        if (unit->mFireBottle.mId == before.mId && unit->mFireBottle.mSerial == before.mSerial)
            return;
        s_flameRelights++;
        if (s_flameRelights <= 20 || s_flameRelights % 100 == 0)
            enhanced::Log("coop: %s: the molotov's flame lit again (it was out; %u so far)", who, s_flameRelights);
    }

    // Drives the partner from the remote state (think hook, the unit is in a scene).
    void DrivePuppet(::game::chara::uPlayerBase* unit)
    {
        game::PlayerState t;
        if (!s_remote.Sample(NowMs(), static_cast<uint32_t>(Opt().interpDelayMs), t))
            return;
        // Grabs (M5): an enemy this PC runs writes the puppet's grab phase (0x517340) and takes
        // life with setLife; both go to the remote player's PC.
        {
            uint32_t phase = unit->mGrabPhase;
            int32_t now = unit->mLife;
            int damage = s_puppetHpWritten > 0 && now < s_puppetHpWritten && phase != 0 ? s_puppetHpWritten - now : 0;
            if (phase != s_puppetGrabPhase || damage > 0)
            {
                if (void* enemyUnit = unit->mpAttacker)
                    enhanced::coop::EnemyPuppetGrab(enemyUnit, phase, damage);
                s_puppetGrabPhase = phase;
            }
        }
        // The damage and grab bits (+0x16EC 0x300), status and grab phase follow the remote player's
        // state (puppet_held.h): the puppet's own damage states never run, so nothing else clears them.
        {
            enhanced::coop::held::Frame hf;
            hf.remoteHeld = (s_remote.Latest().flags & (game::kStateDamage | game::kStateDying)) != 0;
            hf.bits = unit->mCollision;
            hf.phase = unit->mGrabPhase;
            hf.nowMs = NowMs();
            auto a = s_held.Update(hf);
            if (a.setBits)
                unit->onCommonFlag(enhanced::coop::held::kHeldBits);
            else if (a.clearBits)
                unit->offCommonFlag(enhanced::coop::held::kHeldBits);
            uint32_t status = 0, phase = 0;
            if (a.release)
            {
                ReleaseDamageState(unit, status, phase);
                s_puppetGrabPhase = 0; // not a grab event: the enemy didn't write it
            }
            if (a.changed)
                enhanced::Log("coop: puppet %s (%s): bits 0x%X -> 0x%X%s", a.held ? "held" : "free",
                             enhanced::coop::held::WhyText(s_held.LastWhy()), hf.bits & enhanced::coop::held::kHeldBits,
                             unit->mCollision & enhanced::coop::held::kHeldBits,
                             a.release ? "; status and grab phase released" : "");
            if (a.release && (status != 0 || phase != 0))
                enhanced::Log("coop: puppet released: status 0x%X and grab phase %u cleared", status, phase);
        }
        // HP: the remote HP, kept above 0 here (only the owner's PC may kill its character).
        int32_t hp = t.hp > 0 ? t.hp : 1;
        if (unit->mLife != hp)
            unit->mLife = hp;
        s_puppetHpWritten = hp;
        if (s_parkedByUs || t.room != RoomOf(unit))
        {
            // Hidden (or about to be): kept far below the floor.
            if (s_parkedByUs && SceneOf(unit) != nullptr)
            {
                unit->mPos[0] = s_parkPos[0];
                unit->mPos[1] = s_parkPos[1];
                unit->mPos[2] = s_parkPos[2];
            }
            UpdatePlayerPush(unit, false, t);
            return;
        }
        unit->mPos[0] = t.pos[0];
        unit->mPos[1] = t.pos[1];
        unit->mPos[2] = t.pos[2];
        unit->setAngle(t.yaw);
        UpdatePlayerPush(unit, true, t);
        {
            // Fades (puppet_fade.h): out while the remote player's door leads out of this room.
            bool leaving = (t.flags & game::kStateDoor) != 0 && t.doorRoom >= 0 && t.doorRoom != t.listRoom;
            bool was = s_fade.Fading();
            float alpha = s_fade.Update(leaving, NowMs());
            if (leaving && !was)
            {
                char to[16];
                enhanced::FormatRoomCode(t.doorRoom, to);
                enhanced::Log("coop: puppet fades out: the remote player's door to %s started", to);
            }
            SetPuppetAlpha(unit, alpha);
        }
        if (Opt().puppetMotion != 0 && t.motion0 != 0xFFFF)
        {
            uint16_t cur = unit->mMotion0;
            uint16_t want = Opt().puppetMotion == 1 ? t.motion0 : static_cast<uint16_t>((cur & 0xFF00) | (t.motion0 & 0xFF));
            if (want != cur)
            {
                if (enhanced::coop::RemoteMotionOk(unit, want, "puppet"))
                {
                    unit->::game::chara::uCharaBase::animSet(want, 0, 4.0f, t.frame0);
                    s_motionSets++;
                }
            }
            else
            {
                float length = unit->mLastFrame0 + 1.0f;
                if (game::FrameDistance(unit->mFrame0, t.frame0, length, unit->mLoopFrame0) > 8.0f)
                {
                    // Follow-ups (16 Dec 2026): which motions are pulled back (the host counted 95 in pl18): one line a
                    // second at most.
                    static uint32_t s_resyncLogMs;
                    static uint32_t s_resyncQuiet;
                    uint32_t nowMs = NowMs();
                    if (nowMs - s_resyncLogMs >= 1000)
                    {
                        enhanced::Log("coop: puppet: animation frame pulled back: motion %04X frame %.1f -> %.1f (length %.0f, speed %.2f; "
                                      "%u more since the last line)",
                                      want, unit->mFrame0, t.frame0, length, unit->mSpeed0, s_resyncQuiet);
                        s_resyncLogMs = nowMs;
                        s_resyncQuiet = 0;
                    }
                    else
                        s_resyncQuiet++;
                    unit->::game::chara::uCharaBase::animSet(want, 0, 2.0f, t.frame0);
                    s_resyncs++;
                }
            }
            // Follow-ups (16 Dec 2026): the other player's motion speed. The player's think slows some motions (Rebecca's
            // idle plays at a third: layer speed 0.667), the puppet's control stayed at 1 (2.0), so its motion ran three
            // times too fast and was pulled back 4-5 times a second (the net line's "resyncs").
            {
                float speed = game::PuppetLayerSpeed(t.speed0, s_remote.MeasuredLayerSpeed());
                float control = game::PuppetControlSpeed(speed, unit->mSpeed0, ::game::chara::uCharaBase::sMotionSpeedScale);
                if (control >= 0.0f && unit->mMotion0 == want)
                {
                    unit->animSetSpeed(control);
                    s_speedSets++;
                }
            }
            if (Opt().puppetMotion == 1 && t.motion1 != s_appliedMotion1)
            {
                // 0xFFFF clears layer 1 (as the game's animSet does).
                if (t.motion1 == game::kNoMotion || enhanced::coop::RemoteMotionOk(unit, t.motion1, "puppet layer 1"))
                    unit->animSetType(1, t.motion1, 0, 4.0f, t.frame1);
                s_appliedMotion1 = t.motion1;
            }
            // The other PC stopped its characters (its pause menu, a join freeze): the puppet holds that pose
            // instead of playing its last motion on the spot (the resync above only pulls it back every 8 frames).
            if ((t.flags & game::kStateFrozen) && unit->mMotion0 == want)
                unit->::game::chara::uCharaBase::animSet(want, 0, 0.0f, t.frame0);
        }
        if (Opt().puppetWeapon && t.weapon != s_appliedWeapon)
        {
            if (t.weapon != unit->mWeapon && enhanced::coop::RemoteWeaponOk(t.weapon, "puppet"))
            {
                enhanced::Log("coop: puppet weapon %u -> %u", unit->mWeapon, t.weapon);
                WearLoaded(s_puppetLoad, unit, t.weapon, "puppet");
            }
            else
                s_puppetLoad.Cancel();
            s_appliedWeapon = t.weapon;
        }
        else
            TickWear(s_puppetLoad, unit, "puppet");
        KeepMolotovFlame(unit, s_puppetLoad, !s_parkedByUs, "puppet");
        if (s_frame - s_puppetLogFrame >= 300)
        {
            s_puppetLogFrame = s_frame;
            enhanced::Log("coop: puppet at (%.1f, %.1f, %.1f) yaw %.1f motion 0x%04X frame %.1f (remote 0x%04X %.1f) hp %d "
                         "weapon %u (remote %u) remote flags 0x%X think %u/%u",
                         t.pos[0], t.pos[1], t.pos[2], t.yaw * 57.29578f, unit->mMotion0,
                         unit->mFrame0, t.motion0, t.frame0, hp, unit->mWeapon,
                         t.weapon, t.flags, t.thinkState, t.thinkSub);
        }
    }

    // Test session fixes (16 Dec 2026): where the other player was while its puppet is parked here because it is in
    // another room, from the last driven frame (RemotePlayerElsewhere). Kept when its states stop, so the hand-back
    // still knows it once the session is over.
    enhanced::coop::RemotePlace s_apart;
    bool s_apartKnown;
    bool s_apartWaitLogged;

    // Playable frames: parks the puppet while the remote player is in another room, brings it in
    // when they are in the same room, and gives a parked partner back when the AI takes over.
    // Right after a swap: the new puppet (our old character) waits where it is for the other PC's first state of it, with
    // no AI and no hand-over to the AI (the other PC swaps a moment later: until then its states are of our new character,
    // and ReceiveMessages drops them).
    constexpr uint32_t kSwapSettleMs = 3000;
    bool SwapSettling()
    {
        return s_swapSettleUntilMs != 0 && static_cast<int32_t>(s_swapSettleUntilMs - NowMs()) > 0 && s_remote.Count() == 0;
    }

    void ReconcilePuppet(::game::chara::sPlayer* players)
    {
        auto local = players->mpControlled;
        auto partner = players->mpPartner;
        if (local == nullptr || partner == nullptr || SceneOf(local) == nullptr || SwapSettling())
            return;
        bool driven = NetDriven();
        if (driven != s_driven)
        {
            enhanced::Log("coop: partner is now %s", driven ? "the network puppet" : "AI");
            s_driven = driven;
            s_puppetHpWritten = -1;
            s_push.Reset();
            s_pushPresent = false;
            s_held.Reset();
            if (!driven && (partner->mCollision & 1))
                partner->offCommonFlag(1); // the AI's partner is solid again
            if (!driven)
                ReleaseHeld(partner, "the AI takes over");
            // The AI's partner may be in an enemy's grab or a hit (the other player dropped and came back,
            // a mid-game join during a grab). A puppet's own damage states never run (its think state is put
            // back after every hit, enemy_glue): left running here, the grab state met the remote player's
            // motion and a zombie's grab phase 1 and crashed at 0x4FD370, 80 ms after a join resumed.
            if (driven)
                ResetDamageThink(partner, "for the network (the AI's partner was hit or grabbed)");
            s_appliedMotion1 = 0xFFFF;
            s_appliedWeapon = 0xFFFFFFFF;
        }
        if (!driven)
        {
            // The other player spectates while its character is out of the world (the basement fall), or
            // it is away (spectate.h Away: its character waits where it left it, in another room): the unit
            // stays parked, and Hook_SubThinkUpdatePad runs no AI on it, until the split ends or it is back.
            bool away = NetAlive() && enhanced::coop::RemotePlayerAway();
            if (NetAlive() && (enhanced::coop::StoryPeerOutOfWorld() || away))
            {
                if (!s_parkedByUs)
                    Park(partner, away ? "the other player is away (it spectates; its character waits where it left it)"
                                       : "the other player's character is out of play (it fell into dm05)");
                // Below the floor as DrivePuppet keeps a parked puppet, out of the enemies' reach.
                partner->mPos[0] = s_parkPos[0];
                partner->mPos[1] = s_parkPos[1];
                partner->mPos[2] = s_parkPos[2];
                return;
            }
            if (s_parkedByUs && SceneOf(partner) == SceneOf(local) && s_apartKnown && s_apart.room != RoomOf(local))
            {
                // The other player is in another room (its puppet was moved along with this player, hidden): not next
                // to this player. While the session may still come back (a stale state, a reconnect) it stays hidden
                // there, as a partner that stayed behind; once the session is over (the network stopped for good, M19)
                // this game reloads with it as the AI partner in its own room (SyncReloadWithPartnerAt).
                bool over = enhanced::coop::GetConfig().session && net::GetState() == net::State::Off;
                if (over && enhanced::coop::SyncReloadWithPartnerAt(s_apart))
                {
                    s_parkedByUs = false;
                    s_apartKnown = false;
                    s_apartWaitLogged = false;
                    return;
                }
                if (!over)
                {
                    if (!s_apartWaitLogged)
                    {
                        char room[16];
                        enhanced::FormatRoomCode(s_apart.room, room);
                        enhanced::Log("coop: the other player's states stopped while it is in %s: its character stays hidden (it is there, "
                                     "not here) until it comes back or the session is over",
                                     room);
                    }
                    s_apartWaitLogged = true;
                    partner->mPos[0] = s_parkPos[0];
                    partner->mPos[1] = s_parkPos[1];
                    partner->mPos[2] = s_parkPos[2];
                    return;
                }
                enhanced::Log("coop: the hand-back's reload didn't start: the partner comes back next to this player");
                s_apartKnown = false;
            }
            if (s_parkedByUs)
            {
                if (SceneOf(partner) == SceneOf(local))
                {
                    // Back to the AI, next to the local player.
                    float yaw = YawOf(local);
                    float pos[3] = {local->mPos[0] + 120.0f * std::cos(yaw),
                                    local->mPos[1],
                                    local->mPos[2] - 120.0f * std::sin(yaw)};
                    Unpark(partner, SceneOf(local), pos, yaw, "the AI takes over");
                }
                else
                {
                    // In another loaded room: the vanilla "stayed behind" partner, back where it was hidden.
                    partner->mPos[0] = s_parkPos[0];
                    partner->mPos[1] = s_parkPos[1] + kParkDepth;
                    partner->mPos[2] = s_parkPos[2];
                    partner->setModelVisible(kHideParked, true);
                    s_parkedByUs = false;
                    enhanced::Log("coop: puppet unhidden in its own room: the AI takes over");
                }
            }
            return;
        }
        s_apartWaitLogged = false;
        {
            // A new connection (the guest rejoining) has no states yet: the place it left from stays known until its
            // first one, so the join's capture can still put its character there (RemotePlayerLastPlace).
            enhanced::coop::RemotePlace place;
            if (enhanced::coop::RemotePlayerElsewhere(place))
            {
                s_apart = place;
                s_apartKnown = true;
            }
            else if (s_remote.Count() > 0)
                s_apartKnown = false;
        }
        game::PlayerState t;
        if (!s_remote.Sample(NowMs(), static_cast<uint32_t>(Opt().interpDelayMs), t))
            return;
        if (t.room != RoomOf(local))
        {
            if (Opt().park && !s_parkedByUs)
            {
                char room[16];
                enhanced::FormatRoomCode(t.room, room);
                char why[48];
                std::snprintf(why, sizeof(why), "the remote player is in %s", room);
                Park(partner, why);
            }
        }
        else if (s_parkedByUs || SceneOf(partner) != SceneOf(local))
            Unpark(partner, SceneOf(local), t.pos, t.yaw, "the remote player is in this room");
    }


    // uPlayerBase::damage(attacker, hitPos, group, index, u32), vtable +0x88 of the four player vtables.
    constexpr uintptr_t kOnHit = 0x512570;
    constexpr uintptr_t kOnHitSlots[] = {0xCCFD10 + 0x88, 0xCCF900 + 0x88, 0xCCF5A0 + 0x88, 0xCCFA50 + 0x88};
    int32_t s_puppetHp = -1;
    void* s_puppetHpUnit;

    uint32_t __fastcall Hook_OnHit(::game::chara::uPlayerBase* unit, void* /*edx*/, void* attacker, float* hitPos, uint32_t group,
                                    uint32_t index, uint32_t extra)
    {
        int routed = enhanced::coop::EnemyPlayerDamage(unit, attacker, hitPos, group, index);
        if (routed >= 0)
            return static_cast<uint32_t>(routed);
        auto players = Players();
        bool puppet = Opt().partner == PartnerMode::Puppet || (NetPartner() && s_driven);
        if (puppet && Opt().puppetNoDamage && players != nullptr && players->mpPartner == unit)
        {
            enhanced::Log("coop: puppet hit dropped: attacker %p (vtable 0x%08X) group %u index %u extra %u hp %d",
                         attacker, attacker != nullptr ? *static_cast<uint32_t*>(attacker) : 0u, group, index, extra,
                         unit->mLife);
            return 0;
        }
        return unit->onHit(attacker, hitPos, group, index, extra);
    }

    // The partner's think. With partner=network (while connected) or partner=puppet the AI does not
    // run and the unit is placed instead.
    void __fastcall Hook_SubThinkUpdatePad(::game::chara::cPlayerSubThink* think, void* /*edx*/, ::game::chara::uPlayerBase* unit)
    {
        auto players = Players();
        bool partner = players != nullptr && players->mpPartner == unit;
        if (partner && NetPartner() && enhanced::coop::GetConfig().session)
        {
            // This player's own character, parked below the floor while it spectates (a split): no AI. The game's AI
            // there looked for enemies from 100000 units down; once, right after a resync into split 5's spectate in
            // tr1f, its escape (routine 4) ran with no target and asserted (cPlayerSubThink.cpp:1867). Its triggers
            // are suppressed while it spectates, and the swap back at the split's end resets its routine
            // (resetAfterChg). Before the join (the story's NPC) it isn't parked and the AI runs as in single-player.
            if (unit == s_spectateParked && enhanced::coop::StorySpectating())
                return;
            // A unit the network handed back to the AI (a swap, a resync, a drop) keeps the routine it had before
            // the network drove it, while its target was cleared on the way (ReleaseHeld): routines 4 and 5 read it
            // unchecked.
            if (enhanced::coop::held::AiRoutineNeedsTarget(think->mAiType) && unit->mpAttacker == nullptr)
            {
                enhanced::Log("coop: the partner AI's routine %d (step %d) had no target: it starts again from routine 0", think->mAiType,
                             think->mAiStep);
                think->mAiType = 0;
                think->mAiStep = 0;
                think->mAiFC = 0;
            }
        }
        if (partner && NetPartner() && !enhanced::coop::StorySpectating())
        {
            if (SwapSettling())
                return; // a swap just happened: no AI on the other player's new character (it holds its pose)
            if (!NetDriven())
            {
                // A parked unit out of the world (ReconcilePuppet) gets no AI: it would walk off from
                // below the floor towards this player.
                if (!(s_parkedByUs && NetAlive() && (enhanced::coop::StoryPeerOutOfWorld() || enhanced::coop::RemotePlayerAway())))
                    think->updatePad(unit);
                return;
            }
            enhanced::Guarded([&] { DrivePuppet(unit); });
            return;
        }
        if (Opt().partner != PartnerMode::Puppet || !partner)
        {
            think->updatePad(unit);
            return;
        }
        enhanced::Guarded([&]
        {
            auto players = Players();
            if (players == nullptr)
                return;
            auto local = players->mpControlled;
            if (local == nullptr)
                return;
            if (Opt().puppetNoDamage)
            {
                if (s_puppetHpUnit != unit)
                {
                    s_puppetHpUnit = unit;
                    s_puppetHp = unit->mLife;
                }
                int32_t hp = unit->mLife;
                if (hp != s_puppetHp)
                {
                    enhanced::Log("coop: puppet hp %d -> %d by the game; set back", s_puppetHp, hp);
                    unit->mLife = s_puppetHp;
                }
            }
            Sample t;
            if (!PuppetTarget(local, t) || t.room != RoomOf(local) || RoomOf(unit) != t.room)
                return;
            unit->mPos[0] = t.x;
            unit->mPos[1] = t.y;
            unit->mPos[2] = t.z;
            unit->setAngle(t.yaw);
            if (Opt().puppetMotion != 0 && t.motion != 0xFFFF)
            {
                uint16_t cur = unit->mMotion0;
                uint16_t want = Opt().puppetMotion == 1 ? t.motion
                                                        : static_cast<uint16_t>((cur & 0xFF00) | (t.motion & 0xFF));
                if (want != cur)
                {
                    unit->::game::chara::uCharaBase::animSet(want, 0, 4.0f, t.frame);
                    enhanced::Log("coop: puppet motion 0x%04X -> 0x%04X (local 0x%04X frame %.1f) now 0x%04X", cur, want,
                                 t.motion, t.frame, unit->mMotion0);
                }
            }
            if (s_frame - s_puppetLogFrame >= 120)
            {
                s_puppetLogFrame = s_frame;
                enhanced::Log("coop: puppet partner at (%.1f, %.1f, %.1f) yaw %.1f motion 0x%04X", t.x, t.y, t.z,
                             t.yaw * 57.29578f, unit->mMotion0);
            }
        });
    }

    // M6 spectating: this player's character is out of play (a new game before Billy joins), and
    // the controlled unit here is the other player's character. Its think's per-frame state
    // function (cPlayerThink vtable +0x14, which reads the pad) is skipped and the unit is placed
    // from the other player's states instead, as the partner puppet is (DrivePuppet).
    constexpr uintptr_t kThinkUpdatePadSlot = 0xCCBBE8 + 0x14;
    constexpr uintptr_t kThinkUpdatePad = 0x5077E0;           // __thiscall(cPlayerThink*, uPlayer*), ret 4
    uint16_t s_specMotion1 = 0xFFFF;
    uint32_t s_specWeapon = 0xFFFFFFFF;
    uint32_t s_specLogFrame;

    void DriveSpectated(::game::chara::uPlayerBase* unit)
    {
        game::PlayerState t;
        if (!s_remote.Sample(NowMs(), static_cast<uint32_t>(Opt().interpDelayMs), t) || t.room != RoomOf(unit))
            return; // the other player is elsewhere: the story glue warps us after it
        int32_t hp = t.hp > 0 ? t.hp : 1;
        if (unit->mLife != hp)
            unit->mLife = hp;
        unit->mPos[0] = t.pos[0];
        unit->mPos[1] = t.pos[1];
        unit->mPos[2] = t.pos[2];
        unit->setAngle(t.yaw);
        if (t.motion0 != 0xFFFF)
        {
            uint16_t cur = unit->mMotion0;
            if (t.motion0 != cur)
            {
                if (enhanced::coop::RemoteMotionOk(unit, t.motion0, "spectating"))
                    unit->::game::chara::uCharaBase::animSet(t.motion0, 0, 4.0f, t.frame0);
            }
            else
            {
                float length = unit->mLastFrame0 + 1.0f;
                if (game::FrameDistance(unit->mFrame0, t.frame0, length, unit->mLoopFrame0) > 8.0f)
                    unit->::game::chara::uCharaBase::animSet(t.motion0, 0, 2.0f, t.frame0);
            }
            float speed = game::PuppetLayerSpeed(t.speed0, s_remote.MeasuredLayerSpeed());
            float control = game::PuppetControlSpeed(speed, unit->mSpeed0, ::game::chara::uCharaBase::sMotionSpeedScale);
            if (control >= 0.0f && unit->mMotion0 == t.motion0)
                unit->animSetSpeed(control);
            if (t.motion1 != s_specMotion1)
            {
                if (t.motion1 == game::kNoMotion || enhanced::coop::RemoteMotionOk(unit, t.motion1, "spectating layer 1"))
                    unit->animSetType(1, t.motion1, 0, 4.0f, t.frame1);
                s_specMotion1 = t.motion1;
            }
        }
        if (t.weapon != s_specWeapon)
        {
            if (t.weapon != unit->mWeapon && enhanced::coop::RemoteWeaponOk(t.weapon, "spectating"))
                WearLoaded(s_specLoad, unit, t.weapon, "spectating");
            else
                s_specLoad.Cancel();
            s_specWeapon = t.weapon;
        }
        else
            TickWear(s_specLoad, unit, "spectating");
        KeepMolotovFlame(unit, s_specLoad, true, "spectating");
        if (s_frame - s_specLogFrame >= 300)
        {
            s_specLogFrame = s_frame;
            enhanced::Log("coop: story: spectating: %s at (%.1f, %.1f, %.1f) motion 0x%04X hp %d", CharName(t.character), t.pos[0],
                         t.pos[1], t.pos[2], t.motion0, hp);
        }
    }

    void __fastcall Hook_ThinkUpdatePad(::game::chara::cPlayerThink* think, void* /*edx*/, ::game::chara::uPlayerBase* unit)
    {
        auto players = Players();
        if (enhanced::coop::StorySpectating() && players != nullptr && players->mpControlled == unit && NetAlive())
        {
            enhanced::Guarded([&] { DriveSpectated(unit); });
            return;
        }
        think->updatePad(unit);
    }

    // --- A player who controls no character (spectate.h) ---------------------------------------------------
    //
    // * The players' own logic asks for the pad through the calls in sGamePad::kPlayerLogicCalls: a player who
    //   spectates or watches gets the pad with nothing pressed there, so no menu that needs a character (the
    //   inventory, the map, the files in them), no Action trigger and no think reads its keys. The pause menu
    //   (sGamePause) and the loader's F5 menu read the keys themselves and stay.
    // * A spectator stops its character line while the other player's characters stop (FreezeWanted).
    // * The switch-character button's watch and SpectateStart show the other player wherever it is (Away, UpdateAway).

    enhanced::coop::spectate::Away s_away;
    bool s_freezeHeld;                                  // this PC holds its chara line for a spectator's freeze
    enhanced::coop::spectate::FreezeWhy s_freezeWhy;
    uint32_t s_freezeSinceMs;
    uint32_t s_padBlockLogMs;
    bool s_menuPadBlock;       // a menu is open in a session: player 1's keys stay out of the players' logic (SetMenuPadBlock)
    uint32_t s_menuPadBlocks;  // how many menus blocked them

    bool WatchingOther() { return s_away.Mode() != enhanced::coop::spectate::AwayMode::Off; }
    bool AwaySpectating() { return s_away.Spectating(); }
    bool SpectatorStopped() { return s_freezeHeld; }

    // ---- The veil (veil.h): the single-player character change's effect and sound around a change of view -------
    // A swap, a watch's start and end, a follow across rooms and the way back: the sound effects and the filter start;
    // the change runs once the filter shows its frozen frame (2 frames later), the fade-in once the blur has run its
    // time and the room is settled. Each PC plays it for its own change (both in a swap).

    enhanced::coop::veil::Veil s_veil;
    std::vector<std::function<void()>> s_veilChanges; // waiting for the frozen frame
    const char* s_veilWhy = "";

    void VeilRunChanges()
    {
        auto changes = std::move(s_veilChanges);
        s_veilChanges.clear();
        for (auto& change : changes)
            enhanced::Guarded([&] { change(); });
    }

    // Runs change under the veil: at once when the frozen frame already shows (or the fade-in is on: too late to hide
    // it), else at the frozen frame (UpdateVeil).
    void Veiled(const char* why, std::function<void()> change)
    {
        namespace vl = enhanced::coop::veil;
        auto stage = s_veil.Current();
        if (!s_veil.Begin(NowMs()))
        {
            enhanced::Log("coop: veil: %s runs at once (%s)", why, stage == vl::Stage::Black ? "under the frozen frame" : "the fade-in is on");
            change();
            return;
        }
        if (stage == vl::Stage::Idle)
        {
            s_veilWhy = why;
            enhanced::Log("coop: veil: starts for %s", why);
        }
        else
            enhanced::Log("coop: veil: %s waits for the frozen frame too", why);
        s_veilChanges.push_back(std::move(change));
    }

    // The veil before a change that may come (a swap's handshake); VeilCancel when none comes.
    void VeilCover(const char* why)
    {
        if (s_veil.Current() != enhanced::coop::veil::Stage::Idle)
            return;
        s_veil.Cover(NowMs());
        s_veilWhy = why;
        enhanced::Log("coop: veil: starts for %s", why);
    }

    void VeilCancel(const char* why)
    {
        if (s_veil.Current() == enhanced::coop::veil::Stage::Idle)
            return;
        s_veil.Cancel();
        enhanced::Log("coop: veil: no change comes (%s): it fades in", why);
    }

    // This player sees the frozen frame (or it is coming): its keys don't reach the game (the single-player change
    // pauses the units instead).
    bool VeilCovering() { return s_veil.Covering(); }

    // This player controls no character of its own now.
    bool LocalNotInControl()
    {
        // s_swapHolding: a swap's handshake holds both PCs still for a round trip.
        // A together door: this player is ready there (or taken through by the other one's run), held still (story_glue.cpp).
        return enhanced::coop::GetConfig().session && (WatchingOther() || enhanced::coop::StorySpectating() || s_swapHolding || VeilCovering() ||
                                                       enhanced::coop::StoryDoorHeld());
    }

    ::game::pad::cPlayerPad* __fastcall Hook_PlayerLogicPad(::game::pad::sGamePad* pad, void* /*edx*/, int ch)
    {
        uintptr_t from = COOP_RETURN_ADDRESS() - 5;
        bool block = false;
        enhanced::Guarded([&] { block = LocalNotInControl(); });
        if (!block)
            return ch == 0 && s_menuPadBlock ? pad->noInputPad() : pad->getPlayerPad(ch);
        // Logged when a button would have reached the game (the real controls say pressed), at most once a second.
        uint32_t now = NowMs();
        if (now - s_padBlockLogMs >= 1000)
            enhanced::Guarded([&] {
                auto real = pad->getPlayerPad(ch);
                if (real == pad->noInputPad())
                    return;
                const char* what = real->inventoryPressed() ? "the inventory"
                                   : real->mapPressed() ? "the map"
                                   : real->actionPressed() ? "Action"
                                   : real->changeCharacterPressed() ? "switch character"
                                                                    : nullptr;
                if (what == nullptr)
                    return;
                s_padBlockLogMs = now;
                enhanced::Log("coop: input: %s held back from the game (player %d's controls, call from 0x%08X): this player controls no character",
                             what, ch + 1, static_cast<unsigned>(from));
            });
        return pad->noInputPad();
    }

    void UpdateSpectatorFreeze()
    {
        namespace sp = enhanced::coop::spectate;
        if (!s_freezeHeld && !enhanced::coop::GetConfig().session)
            return;
        sp::FreezeFrame f;
        uint32_t now = NowMs();
        enhanced::Guarded([&] {
            f.spectating = enhanced::coop::GetConfig().session && enhanced::coop::StorySpectating();
            f.connected = NetAlive();
            f.mainPhase = s_playableThisFrame;
            if (!f.spectating || !f.connected)
                return;
            game::PlayerState t;
            if (s_remote.Sample(now, static_cast<uint32_t>(Opt().interpDelayMs), t))
                f.remoteFrozen = (t.flags & game::kStateFrozen) != 0;
            auto players = Players();
            auto ctrl = players != nullptr ? players->mpControlled : nullptr;
            f.remoteElsewhere = ctrl != nullptr && s_remote.Latest().room != RoomOf(ctrl);
            f.sinceStateMs = now - s_lastRecvMs;
        });
        auto why = sp::FreezeWanted(f);
        auto gu = ::game::unit::sGameUnit::mpInstance;
        if (gu == nullptr)
            return;
        using ::game::unit::sGameUnit;
        if (why != sp::FreezeWhy::None)
        {
            enhanced::Guarded([&] { gu->holdLine(sGameUnit::kCharaLine, true); });
            if (!s_freezeHeld || why != s_freezeWhy)
                enhanced::Log("coop: spectate: %s: this PC's characters stop too", sp::FreezeWhyText(why));
            if (!s_freezeHeld)
                s_freezeSinceMs = now;
            s_freezeHeld = true;
            s_freezeWhy = why;
        }
        else if (s_freezeHeld)
        {
            enhanced::Guarded([&] { gu->holdLine(sGameUnit::kCharaLine, false); });
            enhanced::Log("coop: spectate: the characters move again after %.2f s (%s)", (now - s_freezeSinceMs) / 1000.0f,
                         !f.spectating ? "this player plays" : !f.connected ? "no connection" : !f.mainPhase ? "not in the main phase here"
                                                                                                             : "the other player's move again");
            s_freezeHeld = false;
            s_freezeWhy = sp::FreezeWhy::None;
        }
    }

    // The spectate across rooms (spectate.h Away): the button's watch and SpectateStart.
    struct AwayPlace
    {
        bool has = false;
        int room = -1; // our character's room (SceneInfo +0x0C) when the follow started
        float pos[3] = {};
        float yaw = 0;
    };
    AwayPlace s_awayPlace;   // where our character was left while this PC follows the other player
    AwayPlace s_awayRestore; // ... handed to UpdateSpectatorOwnUnit at the follow's end (our character goes back there)
    bool s_spectateCalled;   // SpectateStart, until SpectateStop
    char s_spectateLabel[48];
    uint32_t s_awayWarpMs;   // Return: the last warp asked for (again every 3 s while it doesn't arrive)

    void UpdateAway()
    {
        namespace sp = enhanced::coop::spectate;
        sp::AwayFrame f;
        int otherChar = 0;
        if (s_away.Mode() == sp::AwayMode::Off && !s_away.Watching() && !enhanced::coop::GetConfig().session)
            return;
        uint32_t now = NowMs();
        bool ok = enhanced::Guarded([&] {
            auto gi = ::game::game_info::sGameInfo::m_instance;
            auto rc = ::game::room::sRoomControl::m_instance;
            auto players = Players();
            if (gi != nullptr)
                f.cameraTarget = gi->mCameraTarget;
            f.session = enhanced::coop::GetConfig().session && NetPartner();
            f.called = s_spectateCalled;
            // The button as UpdateSwap read it from the real controls (they work while the hook blocks this player's keys):
            // a press let go before 2 s toggles the watch; a hold that reaches 2 s is a swap request and ends a watch.
            f.pressed = s_swapShortPress || (s_swapStopWatch && s_away.Watching());
            if (!f.session || gi == nullptr || rc == nullptr || players == nullptr)
                return;
            f.storySpectating = enhanced::coop::StorySplitSpectating();
            // The last change still being done: the veil, our character's way back, the story's away flag.
            f.settling = s_veil.Covering() || s_awayRestore.has || (enhanced::coop::StorySpectating() && !f.storySpectating && s_away.Mode() == sp::AwayMode::Off);
            f.mainPhase = rc->mPhases.mPhase == enhanced::coop::menu::kPhaseMain;
            f.otherConnected = NetAlive();
            f.otherSpectating = enhanced::coop::RemotePlayerSpectating();
            auto local = players->mpControlled;
            auto partner = players->mpPartner;
            int remoteRoom = f.otherConnected ? s_remote.Latest().room : -1;
            f.otherHere = local != nullptr && partner != nullptr && s_driven && !s_parkedByUs && SceneOf(partner) == SceneOf(local) &&
                          f.otherConnected && remoteRoom == RoomOf(local);
            if (s_awayPlace.has)
            {
                int ownBase = enhanced::BaseRoom(s_awayPlace.room);
                f.inOwnRoom = local != nullptr && SceneOf(local) != nullptr && enhanced::BaseRoom(RoomOf(local)) == ownBase;
                f.otherInOwnRoom = remoteRoom >= 0 && enhanced::BaseRoom(remoteRoom) == ownBase;
            }
            if (local != nullptr && s_away.Mode() != sp::AwayMode::Follow && s_away.Mode() != sp::AwayMode::Return)
            {
                auto think = local->mpThink;
                f.ownHurt = local->mLife <= 0 || (think != nullptr && (think->mState == 2 || think->mState == 3));
            }
            if (f.otherConnected)
                otherChar = s_remote.Latest().character;
        });
        if (!ok)
            return;
        // Ready at a together door (story_glue.cpp): the button is its cancel, not a watch (no spectating at doors).
        if (f.pressed && enhanced::coop::StoryDoorLabel() == 1)
        {
            enhanced::coop::StoryDoorCancel("the switch-character button");
            f.pressed = false;
        }
        auto before = s_away.Mode();
        bool watchBefore = s_away.Watching();
        auto step = s_away.Update(f);
        if (!watchBefore && s_away.Watching())
            enhanced::Log("coop: watch: the switch-character button watches %s", CharName(otherChar));
        // The view changes under the veil (veil.h): the camera target, the follow's start, the way back, the end.
        if (step.cameraOff)
            Veiled("the watch's end", [] {
                if (auto gi = ::game::game_info::sGameInfo::m_instance; gi != nullptr && gi->mCameraTarget == enhanced::coop::spectate::kCameraPartner)
                    gi->mCameraTarget = enhanced::coop::spectate::kCameraControlled;
            });
        if (step.cameraOn)
        {
            Veiled("the watch", [] {
                if (auto gi = ::game::game_info::sGameInfo::m_instance)
                    gi->mCameraTarget = enhanced::coop::spectate::kCameraPartner;
            });
            enhanced::Log("coop: watch: watching %s in this room (%s; the camera follows their character, ours gets no input)", CharName(otherChar),
                         f.called ? "SpectateStart" : "the button");
        }
        if (step.followStart)
        {
            // Our character's place, kept while this PC shows the other player's rooms.
            enhanced::Guarded([&] {
                auto players = Players();
                auto own = players != nullptr ? players->mpControlled : nullptr;
                s_awayPlace = {};
                if (own == nullptr || SceneOf(own) == nullptr)
                    return;
                s_awayPlace.has = true;
                s_awayPlace.room = RoomOf(own);
                for (int i = 0; i < 3; i++)
                    s_awayPlace.pos[i] = own->mPos[i];
                s_awayPlace.yaw = YawOf(own);
            });
            char code[16];
            enhanced::FormatRoomCode(s_awayPlace.room, code);
            enhanced::Log("coop: watch: following %s across rooms (%s); our character stays in %s at (%.1f, %.1f, %.1f)", CharName(otherChar),
                         before == sp::AwayMode::Camera ? "they left the room" : "they are in another room", code, s_awayPlace.pos[0],
                         s_awayPlace.pos[1], s_awayPlace.pos[2]);
            Veiled("the follow across rooms", [] { enhanced::coop::StorySetAway(true, true); });
        }
        if (step.returnStart)
        {
            char code[16];
            enhanced::FormatRoomCode(s_awayPlace.room, code);
            enhanced::Log("coop: watch: back to our character (%s): into %s first", sp::StopWhyText(step.why), code);
            Veiled("the way back", [] { enhanced::coop::StorySetAway(true, false); });
            s_awayWarpMs = 0;
        }
        if (step.followEnd)
        {
            char code[16];
            enhanced::FormatRoomCode(s_awayPlace.room, code);
            enhanced::Log("coop: watch: in %s: our character back at (%.1f, %.1f, %.1f)%s", code, s_awayPlace.pos[0], s_awayPlace.pos[1],
                         s_awayPlace.pos[2], before == sp::AwayMode::Return ? "" : " (the other player came here)");
            AwayPlace place = s_awayPlace;
            s_awayPlace = {};
            Veiled("the follow's end", [place] {
                s_awayRestore = place;
                enhanced::coop::StorySetAway(false, false);
            });
        }
        if (step.cameraOff && !step.followStart)
            enhanced::Log("coop: watch: back to our character (%s)", sp::StopWhyText(step.why));
        if (step.refused != sp::Refusal::None)
        {
            enhanced::Log("coop: watch: the switch-character button does nothing now: %s", sp::RefusalText(step.refused));
            if (step.refused == sp::Refusal::NotPlaying)
            {
                char text[96];
                std::snprintf(text, sizeof(text), "%s isn't in play.", CharName(otherChar));
                enhanced::coop::InviteShowNote(text, 2.0f);
            }
        }
        if (watchBefore && !s_away.Watching() && step.why != sp::StopWhy::None)
            enhanced::Log("coop: watch: the button's watch ends (%s)", sp::StopWhyText(step.why));
        // Return: into our character's room (again every 3 s while the warp doesn't arrive).
        if (s_away.Mode() == sp::AwayMode::Return && s_awayPlace.has && !f.inOwnRoom && f.mainPhase && now - s_awayWarpMs >= 3000 &&
            enhanced::CanRequestWarp() && s_veil.Current() != enhanced::coop::veil::Stage::Out)
        {
            s_awayWarpMs = now;
            int room = enhanced::BaseRoom(s_awayPlace.room);
            bool okWarp = enhanced::RequestRoomWarp(room, 0);
            char code[16];
            enhanced::FormatRoomCode(room, code);
            enhanced::Log("coop: watch: into %s, where our character is (%s)", code, okWarp ? "warp requested" : "warp refused");
        }
        auto& d = EnhancedDebugState;
        d.awayMode = static_cast<int32_t>(s_away.Mode());
        d.awayRoom = s_awayPlace.has ? s_awayPlace.room : -1;
    }

    // Every frame after the swap and the watch: the veil's filter, sound and changes (veil.h).
    void UpdateVeil()
    {
        namespace vl = enhanced::coop::veil;
        if (s_veil.Current() == vl::Stage::Idle)
            return;
        vl::Frame f;
        f.nowMs = NowMs();
        ::game::filter::uCharaChangeFilter* filter = nullptr;
        enhanced::Guarded([&] {
            auto rc = ::game::room::sRoomControl::m_instance;
            auto players = Players();
            // The filter's start reads both characters' scenes (0x6110A0): none without them.
            if (rc == nullptr || players == nullptr || players->mpControlled == nullptr || players->mpPartner == nullptr)
                return;
            filter = rc->mpCharaChangeFilter;
            f.filter = filter != nullptr;
            if (filter != nullptr)
            {
                f.filterState = filter->mState;
                f.blurDone = filter->blurDone();
            }
            int doorRoom = -1, e = 0, m = 0, d = 0;
            f.settled = s_playableThisFrame && rc->mPhases.mPhase == enhanced::coop::menu::kPhaseMain && !enhanced::DoorInProgress(doorRoom, e, m, d) &&
                        enhanced::CanRequestWarp();
        });
        if (!enhanced::coop::GetConfig().session)
        {
            // The session ended: the changes run, a frozen frame fades in.
            bool frozen = filter != nullptr && filter->mState >= 1 && filter->mState <= vl::kFilterFrozen;
            if (frozen)
                enhanced::Guarded([&] { ::game::room::sRoomControl::m_instance->startCharaChangeFilterFadeIn(vl::kFadeInHold); });
            enhanced::Log("coop: veil: ends with the session (%s)%s", s_veilWhy, frozen ? ": the frozen frame fades in" : "");
            s_veil.Reset();
            VeilRunChanges();
            return;
        }
        auto step = s_veil.Update(f);
        uint32_t ms = f.nowMs - s_veil.StartMs();
        if (step.start)
        {
            enhanced::Guarded([&] {
                if (auto sound = ::game::sound::sBH0Sound::mpInstance)
                {
                    sound->FXReq(vl::kSeOut, 0xFF, 0xFF, 0x7F);
                    sound->FXReq(vl::kSeOut2, 0xFF, 0xFF, 0x7F);
                }
                ::game::room::sRoomControl::m_instance->startCharaChangeFilterBlur();
            });
            enhanced::Log("coop: veil: out (%s): sound effects 0x%X and 0x%X, the character change's filter starts", s_veilWhy, vl::kSeOut, vl::kSeOut2);
        }
        if (step.apply)
        {
            enhanced::Log("coop: veil: %s after %u ms: the change runs (%s)", step.unveiled ? "no frozen frame" : "the frozen frame shows", ms, s_veilWhy);
            VeilRunChanges();
        }
        if (step.fadeIn)
        {
            enhanced::Guarded([&] { ::game::room::sRoomControl::m_instance->startCharaChangeFilterFadeIn(vl::kFadeInHold); });
            enhanced::Log("coop: veil: fade-in after %u ms (%s)", ms, s_veilWhy);
        }
        if (step.done)
        {
            enhanced::Log("coop: veil: done after %u ms (%s)%s", ms, s_veilWhy, step.lost ? ": the filter left its frozen frame on its own (a load)" : "");
            VeilRunChanges();
        }
    }

    // sApp: the main loop skips frames while mRunInBackground is 0 and the window is not focused.

    DWORD WINAPI BackgroundThread(LPVOID)
    {
        bool logged = false;
        bool setByUs = false;
        for (;;)
        {
            enhanced::Guarded([&]
            {
                auto app = ::mt::sApp::mpInstance;
                // M19: a session that ended gives the game back its own rule (pause while unfocused).
                if (!Opt().background)
                {
                    if (setByUs && app != nullptr)
                        app->mRunInBackground = 0;
                    setByUs = false;
                    return;
                }
                if (app != nullptr && app->mRunInBackground == 0)
                {
                    setByUs = true;
                    app->mRunInBackground = 1;
                    if (!logged)
                    {
                        logged = true;
                        enhanced::Log("coop: background=1: sApp+0x20 set, the game keeps running unfocused");
                    }
                }
            });
            Sleep(250);
        }
    }

    // Read-only poll of the game-state flags (sGameInfo +0x50) and the room phase (sRoomControl +0xCC).
    DWORD WINAPI FlagWatchThread(LPVOID)
    {
        uint32_t last = 0xFFFFFFFF;
        for (;;)
        {
            uint32_t flags = 0, phase = 0xFFFFFFFF;
            bool ok = enhanced::Guarded([&]
            {
                auto gs = ::game::game_info::sGameInfo::m_instance;
                if (gs != nullptr)
                    flags = gs->mFlags;
                auto rc = ::game::room::sRoomControl::m_instance;
                if (rc != nullptr)
                    phase = static_cast<uint32_t>(rc->mPhases.mPhase);
            });
            if (ok && flags != last)
            {
                enhanced::Log("coop: flag_watch 0x%08X (bit 14 %s, bit 1 %s) room phase %d", flags,
                             (flags & 0x4000) ? "SET" : "clear", (flags & 0x2) ? "set" : "clear", static_cast<int>(phase));
                last = flags;
            }
            Sleep(5);
        }
    }

    // --- Per frame ----------------------------------------------------------------------------

    uint32_t s_lastGameFlags = 0xFFFFFFFF;
    void* s_deletedWatch;          // the unit DeleteOwnCharacter deleted, until sPlayer's partner slot lets go of it
    uint32_t s_deletedWatchFrames;
    uint32_t s_deletedWatchConnection; // the watch ends with the session it started in (log only)

    // SubDelete (0x56FDD0, the ch03 cable car): saves the partner's arrange node, takes the unit out of
    // its scene, moves its arrange node to pl0f (a type-5 node with id 0xFF there: 0x40FFC0 finds it,
    // and SetEnemyFlag 95 in pl0f T4 respawns the partner from it), clears the old node's type and
    // deletes the unit. The PC that keeps playing runs it in the script; the spectator's PC runs it
    // here on its own character (the partner after the swap), so both PCs have the same arrange and
    // the respawn is the only unit of that character. If the shared state already moved the node
    // (no free pl0f node), only the unit is taken out and deleted.

    void DeleteOwnCharacter(::game::chara::uPlayerBase* unit)
    {
        auto arrange = ::game::arrange::sArrange::m_instance;
        int node = arrange != nullptr ? arrange->getUID_AreaType(0x9C, 5, 0xFF) : -1;
        char room[16];
        enhanced::FormatRoomCode(RoomOf(unit), room);
        if (node >= 0)
        {
            enhanced::Log("coop: story: %s is deleted here as in single-player (SubDelete; in %s, respawn node %d)",
                         CharacterOf(unit) == 2 ? "Billy" : "Rebecca", room, node);
            ::game::script::cEventCmd::evCmd_SubDelete(nullptr);
        }
        else
        {
            enhanced::Log("coop: story: %s is deleted here as in single-player (in %s; the arrange came by shared state)",
                         CharacterOf(unit) == 2 ? "Billy" : "Rebecca", room);
            ::game::scene::sSceneInfo::m_instance->leaveChara(unit);
            ::game::chara::sGameChara::m_instance->charDelete(unit);
        }
        auto players = Players();
        enhanced::Log("coop: story: after the delete: controlled %p, partner %p", players->mpControlled,
                     players->mpPartner);
        s_parkedByUs = false;
        s_spectateParked = nullptr;
        s_deletedWatch = unit;
        s_deletedWatchFrames = 0;
        s_deletedWatchConnection = net::ConnectionCount();
    }

    // sPlayer's two character slots (+0x20 / +0x30, unit at +0x2C / +0x3C) are tracked references
    // (vtable 0xCBD01C, registered through 0x771C80 / 0x771C40 by swapSlots 0x4EB980): the delete
    // above only requests the unit's end (vtable +0x3C), and the slot keeps the unit until the unit
    // is really gone. Logged so the gap is known (M11: the dangling-pointer question of M6c).
    void WatchDeletedPartner()
    {
        if (s_deletedWatch == nullptr)
            return;
        if (net::ConnectionCount() != s_deletedWatchConnection)
        {
            s_deletedWatch = nullptr; // a new session: that unit is long gone
            return;
        }
        auto players = Players();
        void* partner = players != nullptr ? players->mpPartner : nullptr;
        s_deletedWatchFrames++;
        if (partner != s_deletedWatch)
        {
            enhanced::Log("coop: story: the deleted unit left sPlayer's partner slot after %u frame(s) (partner now %p)", s_deletedWatchFrames, partner);
            s_deletedWatch = nullptr;
        }
        else if (s_deletedWatchFrames == 600)
        {
            enhanced::Log("coop: story: sPlayer's partner slot still holds the deleted unit %p after 600 frames", partner);
            s_deletedWatch = nullptr;
        }
    }

    // A spectator's own character (the partner unit after the swap) is out of play: hidden and kept
    // below the floor, so neither the AI nor an enemy moves it. When the player plays again it is
    // the controlled unit again (ApplyCharacter) and is put next to the character it watched.
    // Returns true when it unparked this player's unit this frame (the swap back waits a frame).
    bool UpdateSpectatorOwnUnit(::game::chara::sPlayer* players, bool spectating)
    {
        auto ctrl = players->mpControlled;
        auto partner = players->mpPartner;
        int own = Opt().character == PlayerCharacter::Billy ? 2 : 1;
        if (spectating)
        {
            if (partner == nullptr || CharacterOf(partner) != own || ctrl == nullptr)
                return false;
            if (enhanced::coop::StorySpectatorDeleted())
            {
                // Once (P7): sPlayer's partner slot keeps the deleted unit for a few frames (WatchDeletedPartner).
                if (partner != s_deletedWatch)
                    DeleteOwnCharacter(partner);
                return false;
            }
            // Before the join the unit is the story's NPC (tr08 after Demo 2): shown and moved by the
            // game as on the other PC, which runs the same script; the join swaps to it from there.
            if (s_spectateParked == nullptr && enhanced::coop::StorySpectatorIsStoryNpc())
            {
                if (s_storyNpcLogged != partner)
                {
                    char room[16];
                    enhanced::FormatRoomCode(RoomOf(partner), room);
                    enhanced::Log("coop: this player's character is the story's NPC in %s at (%.1f, %.1f, %.1f) until it joins: "
                                 "shown as in single-player, not parked", room, partner->mPos[0], partner->mPos[1], partner->mPos[2]);
                    s_storyNpcLogged = partner;
                }
                return false;
            }
            if (s_spectateParked != partner)
            {
                // The other player's puppet was parked (the players in different rooms) and the swap made it the watched
                // character (P1): shown, and the park is this player's character's now. Park returned at once while
                // s_parkedByUs was set, and kept the puppet's spot: the watched character stayed hidden (reason 8) and
                // this player's own wasn't parked.
                if (s_parkedByUs)
                {
                    ctrl->setModelVisible(kHideParked, true);
                    s_parkedByUs = false;
                    enhanced::Log("coop: spectate: the parked puppet is the watched character now: shown");
                }
                Park(partner, "this player spectates");
                s_spectateParked = partner;
                // Where single-player keeps this character for the split (the Centurion's cage): parked below
                // that place, so a capture records her there and, alone, she comes back there
                // (StorySoloPlaysOther). The PC that plays gets there from sh1d T15's CheckBgChange, which
                // carries her up with the cage; here the park had kept her at the key below it.
                float place[3], yaw = 0;
                int baseRoom = SceneOf(partner) != nullptr ? static_cast<int>(SceneOf(partner)->mBaseRoom) : -1;
                if (enhanced::coop::StorySpectatorPlace(baseRoom, place, yaw))
                {
                    s_parkPos[0] = place[0];
                    s_parkPos[1] = place[1] - kParkDepth;
                    s_parkPos[2] = place[2];
                    partner->setAngle(yaw);
                    enhanced::Log("coop: this player's character parked below its place in the split, (%.1f, %.1f, %.1f)", place[0], place[1],
                                 place[2]);
                }
            }
            partner->mPos[0] = s_parkPos[0];
            partner->mPos[1] = s_parkPos[1];
            partner->mPos[2] = s_parkPos[2];
            for (int k = 0; k < 3; k++)
                s_spectateParkPos[k] = s_parkPos[k];
            s_spectateParkKnown = true;
            return false;
        }
        if (s_spectateParked == nullptr)
            return false;
        // Back into the watched character's scene before the swap (called before ApplyCharacter):
        // the parked unit may have stayed behind in an older room (ch03 when the players met again
        // in pl0f). The swap back comes a frame later. Known: after the ch03 split the swap back
        // at pl0f T4 still asserts at cPlayerThink.cpp:1022 (0x4FADD0), the tr0f join's does not.
        ::game::chara::uPlayerBase* ownUnit = partner == s_spectateParked ? partner : ctrl == s_spectateParked ? ctrl : nullptr;
        ::game::chara::uPlayerBase* other = ownUnit == partner ? ctrl : partner;
        if (ownUnit != nullptr && ownUnit == partner && other != nullptr && SceneOf(other) != nullptr && SceneOf(ownUnit) == SceneOf(other) &&
            enhanced::coop::StorySoloPlaysOther())
        {
            // Alone in the Centurion's split: the AI partner where the game put her (the cage), the other
            // character stays the controlled one (DesiredMode).
            float pos[3] = {s_parkPos[0], s_parkPos[1] + kParkDepth, s_parkPos[2]};
            Unpark(ownUnit, SceneOf(other), pos, YawOf(ownUnit), "no other player: the AI partner where the game put it, as in single-player");
            s_spectateParked = nullptr;
            s_spectateParkKnown = false;
            return true;
        }
        if (ownUnit != nullptr && other != nullptr && SceneOf(other) != nullptr && s_awayRestore.has &&
            enhanced::BaseRoom(SceneOf(other)->mRoom) == enhanced::BaseRoom(s_awayRestore.room))
        {
            // Back from away (spectate.h Away): our character where this player left it.
            s_awayRestore.has = false;
            Unpark(ownUnit, SceneOf(other), s_awayRestore.pos, s_awayRestore.yaw, "this player is back: where it left its character");
            s_spectateParked = nullptr;
            s_spectateParkKnown = false;
            return true;
        }
        s_awayRestore.has = false;
        if (ownUnit != nullptr && other != nullptr && SceneOf(other) != nullptr)
        {
            // The spot must lie in a camera zone of the scene: a demo's end looks the camera up at
            // the controlled unit's position and asserts without one (coop/unpark.h).
            auto scene = SceneOf(other);
            float ownPos[3] = {ownUnit->mPos[0], ownUnit->mPos[1], ownUnit->mPos[2]};
            float otherPos[3] = {other->mPos[0], other->mPos[1], other->mPos[2]};
            auto spot = enhanced::coop::unpark::Choose(ownPos, YawOf(ownUnit), s_spectateParkPos, s_spectateParkKnown, otherPos, YawOf(other),
                                       [scene](const float* p) { return InCameraZone(scene, p) != 0; });
            enhanced::Log("coop: own character back %s at (%.1f, %.1f, %.1f) (camera zone %d; the unit was at (%.1f, %.1f, %.1f))",
                         enhanced::coop::unpark::SourceName(spot.source), spot.pos[0], spot.pos[1], spot.pos[2], InCameraZone(scene, spot.pos), ownPos[0], ownPos[1], ownPos[2]);
            Unpark(ownUnit, scene, spot.pos, spot.yaw, "this player plays again");
            s_spectateParked = nullptr;
            s_spectateParkKnown = false;
            return true;
        }
        else
            s_parkedByUs = false;
        s_spectateParked = nullptr;
        s_spectateParkKnown = false;
        return false;
    }

    // Diagnostics: each player unit's think must name the unit as its owner (cPlayerThink.cpp:1022
    // asserts otherwise). Logs the first frame that breaks it, and when it heals.
    bool s_thinksBad;
    void CheckThinks(::game::chara::sPlayer* players, const char* when)
    {
        bool bad = false;
        char line[256];
        size_t n = 0;
        line[0] = '\0';
        for (bool controlled : {true, false})
        {
            auto unit = controlled ? players->mpControlled : players->mpPartner;
            auto think = unit != nullptr ? unit->mpThink : nullptr;
            auto owner = think != nullptr ? think->mpOwner : nullptr;
            if (unit != nullptr && think != nullptr && owner != unit)
                bad = true;
            n += std::snprintf(line + n, sizeof(line) - n, " %s %p think %p owner %p state %d;", controlled ? "ctrl" : "partner",
                               static_cast<void*>(unit), static_cast<void*>(think), static_cast<void*>(owner), think != nullptr ? think->mState : -1);
        }
        if (bad != s_thinksBad || (when != nullptr && when[0] != '\0'))
            enhanced::Log("coop: thinks %s%s%s:%s", bad ? "INCONSISTENT" : "ok", when != nullptr && when[0] ? " " : "", when != nullptr ? when : "", line);
        s_thinksBad = bad;
    }

    // Makes the configured character the controlled one, the way CharChange2 does within one scene.
    void ApplyCharacter(::game::chara::sPlayer* players)
    {
        int desired = DesiredMode();
        auto ctrl = players->mpControlled;
        auto partner = players->mpPartner;
        if (desired < 0 || ctrl == nullptr || partner == nullptr || CharacterOf(ctrl) == desired)
            return;
        bool solo = SoloMode() > 0;
        if (solo && SceneOf(partner) != SceneOf(ctrl))
        {
            // Alone, the other character in another room: no swap across rooms here (the game's zap would load
            // that room); it waits until they share a room.
            static uint32_t s_soloLogged;
            if (s_soloLogged++ == 0)
                enhanced::Log("coop: alone: %s plays in this split, but is in another room: no swap", desired == 2 ? "billy" : "rebecca");
            return;
        }
        enhanced::Log("coop: playerChange(%d): controlled %s -> %s%s", desired, CharacterOf(ctrl) == 2 ? "billy" : "rebecca",
                     desired == 2 ? "billy" : "rebecca", solo ? " (alone: the character the story has in play)" : "");
        if (solo && s_soloFrom == 0)
            s_soloFrom = CharacterOf(ctrl);
        else if (!solo)
            s_soloFrom = 0;
        players->playerChange(desired);
        players->resetAfterChg();
        ctrl = players->mpControlled;
        partner = players->mpPartner;
        if (ctrl != nullptr && partner != nullptr && ctrl->getScene() == partner->getScene())
            FollowCameraTo(ctrl, "the character change");
        enhanced::Log("coop: controlled is now %s (unit %p), partner %p", CharacterOf(ctrl) == 2 ? "billy" : "rebecca",
                     ctrl, partner);
        CheckThinks(players, "after the swap");
    }

    // --- Hold to swap characters (swap.h) --------------------------------------------------------------------------
    //
    // UpdateSwap, every late frame before UpdateAway: the button (real controls, or the bot's CoopTest 30), the
    // request's flag in our PlayerState, the host's decision and the handshake (SwapGo / SwapReady / SwapCommit), the
    // swap itself (SwapCommit), and the labels (UpdateSwapOverlay).

    namespace sw = enhanced::coop::swap;
    struct SwapInMessage
    {
        uint16_t type;
        std::vector<uint8_t> payload;
        uint64_t ticket; // the sync inbox's messages before it (SyncInboxTicket): applied first
    };
    std::vector<SwapInMessage> s_swapInbox;
    sw::Fade s_labelFade, s_swapLocalFade, s_swapRemoteFade, s_doorHintFade;
    bool s_labelFromFlags; // the label follows the flags' split roles (no story session: logged once per gap)
    char s_labelText[48], s_swapLocalText[48], s_swapRemoteText[48];
    uint32_t s_labelSinceMs;
    char s_otherName[32];
    uint32_t s_otherNameMs;
    sw::Refusal s_swapLastRefusal;
    sw::Refusal s_swapWaitLogged; // the last refusal a waiting request logged (once per reason)
    bool s_remoteWantLogged;

    // The switch-character button held now, read from the real controls as the game's zap reads it pressed: the
    // keyboard's key 16 of the keymap (sKeyboard held bits) or the pad's zap button (sPad held buttons & the control
    // type's mask), player 1's.
    bool SwitchCharacterHeld(uint32_t now)
    {
        uint32_t virtualUntil = s_swapVirtualUntil;
        if (virtualUntil != 0 && static_cast<int32_t>(virtualUntil - now) > 0)
            return true;
        bool held = false;
        enhanced::Guarded([&] {
            using namespace ::game::pad;
            auto gp = sGamePad::mpInstance;
            auto pad = gp != nullptr ? gp->mPlayers[0].mpPad : nullptr;
            if (pad == nullptr || pad == gp->noInputPad() || s_menuPadBlock)
                return;
            auto keys = pad->mpKeyControl;
            auto kb = ::mt::sKeyboard::mpInstance;
            if (keys != nullptr && keys->mVtable == cKeyControl::kVtable && kb != nullptr)
                held = kb->on(keys->mKeys[cKeyControl::kChangeCharacter]);
            auto pc = pad->mpPadControl;
            if (pc != nullptr && (pc->mVtable == cPadControl::kVtables[0] || pc->mVtable == cPadControl::kVtables[1]) &&
                pc->mType < cPadControl::kMaxTypes)
            {
                uint32_t mask = (&ButtonMasks::mRows)[pc->mType].mMasks[ButtonMasks::kChangeCharacter];
                held = held || (mask != 0 && (gp->heldButtons(pc->mPad) & mask) != 0);
            }
        });
        return held;
    }

    // The other player's name as the overlay can draw it (its session name: the Steam persona, or --name), else its
    // character's. Read again every 2 s (a name never goes to the log).
    const char* OtherName(uint32_t now)
    {
        if (s_otherName[0] == '\0' || now - s_otherNameMs >= 2000)
        {
            s_otherNameMs = now;
            std::string peer = net::PeerName();
            sw::ScreenName(peer.c_str(), s_otherName, sizeof(s_otherName));
            if (s_otherName[0] == '\0')
            {
                int c = NetAlive() ? s_remote.Latest().character : (Opt().character == PlayerCharacter::Billy ? 1 : 2);
                std::snprintf(s_otherName, sizeof(s_otherName), "%s", CharName(c));
            }
        }
        return s_otherName;
    }

    // Our character as the other PC takes it over.
    sw::Handover OwnHandover()
    {
        sw::Handover h;
        enhanced::Guarded([&] {
            auto players = Players();
            auto ctrl = players != nullptr ? players->mpControlled : nullptr;
            if (ctrl == nullptr)
                return;
            h.character = static_cast<uint8_t>(CharacterOf(ctrl));
            int32_t life = ctrl->mLife;
            h.hp = static_cast<int16_t>(life < 1 ? 1 : life > 32767 ? 32767 : life);
            h.room = RoomOf(ctrl);
            for (int i = 0; i < 3; i++)
                h.pos[i] = ctrl->mPos[i];
            h.yaw = YawOf(ctrl);
            h.status = ctrl->mStatus;
            h.weapon = ctrl->mWeapon;
        });
        return h;
    }

    // What this PC sees for a swap now (swap::Evaluate).
    sw::Conditions SwapConditions()
    {
        sw::Conditions c;
        enhanced::Guarded([&] {
            namespace co = enhanced::coop;
            c.connected = co::GetConfig().session && NetPartner() && net::GetState() == net::State::Connected && NetAlive();
            if (!c.connected)
                return;
            // Away (spectate.h): not a split's spectator; the swap waits until it is back (the hold ends a watch).
            c.spectating = co::StorySplitSpectating();
            bool otherAway = co::RemotePlayerAway();
            c.otherSpectating = co::RemotePlayerSpectating() && !otherAway;
            int story = co::StorySwapBlocked();
            c.event = story == 1;
            c.storyForced = story >= 2;
            c.handOver = story == 3;
            auto rc = ::game::room::sRoomControl::m_instance;
            auto gi = ::game::game_info::sGameInfo::m_instance;
            c.mainPhase = s_playableThisFrame && rc != nullptr && rc->mPhases.mPhase == co::menu::kPhaseMain;
            if (gi != nullptr && gi->mCameraTarget == 2)
                c.event = true; // a script's camera
            int doorRoom = -1, e = 0, m = 0, d = 0;
            c.door = enhanced::DoorInProgress(doorRoom, e, m, d) || !enhanced::CanRequestWarp() || s_swapPlace.has || s_away.Spectating() ||
                     otherAway;
            auto gu = ::game::unit::sGameUnit::mpInstance;
            c.menu = s_menuPause.Menu() != co::menu::Kind::None || (gu != nullptr && gu->lineStopped(::game::unit::sGameUnit::kCharaLine));
            auto players = Players();
            auto ctrl = players != nullptr ? players->mpControlled : nullptr;
            if (ctrl == nullptr)
                c.mainPhase = false;
            else
            {
                auto think = ctrl->mpThink;
                c.hurt = ctrl->mLife <= 0 || (ctrl->mCollision & kCollisionHeld) != 0 || (think != nullptr && (think->mState == 2 || think->mState == 3));
            }
            const auto& r = s_remote.Latest();
            c.otherHurt = (r.flags & (game::kStateDamage | game::kStateDying)) != 0;
            c.otherBusy = (r.flags & game::kStatePlayable) == 0 || (r.flags & (game::kStateFrozen | game::kStateDoor)) != 0;
            // Apart: the other player's room must be one this PC can warp into.
            if (ctrl != nullptr && r.room != RoomOf(ctrl) && (r.room < 0 || enhanced::WarpRoomProblem(r.room) != nullptr))
                c.door = true;
            const char* why = nullptr;
            c.syncBusy = !co::SyncSwapReady(why);
        });
        return c;
    }

    void SwapHoldCharacters(bool hold)
    {
        if (hold == s_swapHolding)
            return;
        s_swapHolding = hold;
        enhanced::Guarded([&] {
            if (auto gu = ::game::unit::sGameUnit::mpInstance)
                gu->holdLine(::game::unit::sGameUnit::kCharaLine, hold);
        });
        enhanced::Log("coop: swap: %s", hold ? "this PC's characters hold still for the handshake (no input)" : "the characters move again");
    }

    void SwapSend(sw::SwapMessage type, uint16_t serial, sw::Refusal refusal)
    {
        sw::Message m;
        m.serial = serial;
        m.refusal = refusal;
        if (type != sw::SwapMessage::Go && refusal == sw::Refusal::None)
            m.handover = OwnHandover();
        auto bytes = sw::Encode(type, m);
        bool ok = net::SendReliable(static_cast<uint16_t>(type), bytes.data(), bytes.size());
        static const char* const kNames[] = {"SwapGo", "SwapReady", "SwapCommit"};
        enhanced::Log("coop: swap: %s %u sent (%s)%s", kNames[static_cast<uint16_t>(type) - static_cast<uint16_t>(sw::SwapMessage::Go)], serial,
                     refusal == sw::Refusal::None ? "ok" : sw::RefusalText(refusal), ok ? "" : " - SEND FAILED");
    }

    // A split's roles change hands (SwapCommit, after the character and its parts flipped). Nobody moves and no unit
    // changes control here: the spectator's controlled unit already is the character in play (driven by the other PC's
    // states), and the player who played keeps its unit, now driven by the new player's states (Hook_ThinkUpdatePad).
    // What changes is whose own character is out of play: the parks change hands.
    void SwapHandOver(::game::chara::sPlayer* players, const sw::Handover& peer, bool selfOut, const float* outPlace, float outYaw, int oldChar,
                      int newChar, uint32_t now)
    {
        auto ctrl = players->mpControlled;
        auto partner = players->mpPartner;
        if (selfOut)
        {
            // This player spectated: it plays the character in play from where the other PC had it, with its life,
            // poison and weapon.
            ResetDamageThink(ctrl, "(the swap: the roles change hands)");
            ctrl->mLife = peer.hp > 0 ? peer.hp : 1;
            ctrl->mStatus = (ctrl->mStatus & ~1u) | (peer.status & 1u);
            if (peer.weapon != ctrl->mWeapon && game::ValidWeapon(peer.weapon))
            {
                s_localLoadUnit = ctrl;
                s_localLoadWho = "swap";
                s_localLoadAsInventory = false;
                WearLoaded(s_localLoad, ctrl, peer.weapon, s_localLoadWho);
            }
            if (peer.room == RoomOf(ctrl))
            {
                for (int i = 0; i < 3; i++)
                    ctrl->mPos[i] = peer.pos[i];
                ctrl->setAngle(peer.yaw);
            }
            FollowCameraTo(ctrl, "the swap: the roles change hands");
            // Its own character, out of play and parked, is the other player's now. Where single-player keeps it (the
            // cage): shown there as the AI partner, as the PC that plays has it. Out of the world (the fall): it stays
            // parked as the other player's puppet (ReconcilePuppet keeps it there, StoryPeerOutOfWorld).
            if (partner != nullptr && partner == s_spectateParked)
            {
                s_spectateParked = nullptr;
                s_spectateParkKnown = false;
                if (outPlace != nullptr && SceneOf(ctrl) != nullptr)
                {
                    s_parkedByUs = true; // Unpark's state: the puppet's park
                    Unpark(partner, SceneOf(ctrl), outPlace, outYaw, "the other player's character now, out of play: the AI partner where the game keeps it");
                }
                else
                    s_parkedByUs = true;
            }
        }
        else if (partner != nullptr && s_parkedByUs)
        {
            // This player played and spectates now: the other player's parked character (out of the world) is its own,
            // parked where it is (UpdateSpectatorOwnUnit keeps it there). The cage's AI partner, shown, is parked by
            // UpdateSpectatorOwnUnit below its place.
            s_spectateParked = partner;
            s_parkedByUs = false;
            for (int k = 0; k < 3; k++)
                s_spectateParkPos[k] = s_parkPos[k];
            s_spectateParkKnown = true;
        }
        s_swapSettleUntilMs = now + kSwapSettleMs;
        s_swaps++;
        char code[16];
        enhanced::FormatRoomCode(RoomOf(ctrl), code);
        enhanced::Log("coop: swap %u done: the split's roles change hands: this player %s %s now (was %s) in %s; %s at (%.1f, %.1f, %.1f) hp %d",
                     s_swaps, selfOut ? "plays" : "spectates", CharName(newChar), CharName(oldChar), code, CharName(CharacterOf(ctrl)), ctrl->mPos[0],
                     ctrl->mPos[1], ctrl->mPos[2], static_cast<int>(ctrl->mLife));
        CheckThinks(players, "after the hand-over");
    }

    // The swap on this PC: our character becomes the other player's and back (the host stays the host).
    void SwapCommit(const sw::Handover& peer)
    {
        namespace co = enhanced::coop;
        uint32_t now = NowMs();
        enhanced::Guarded([&] {
            auto players = Players();
            auto ctrl = players != nullptr ? players->mpControlled : nullptr;
            auto partner = players != nullptr ? players->mpPartner : nullptr;
            if (ctrl == nullptr || partner == nullptr)
            {
                enhanced::Log("coop: swap: FAILED: no controlled unit or partner here");
                return;
            }
            // A split's roles change hands (swap.h, Conditions::handOver): one of the players spectates. Its controlled
            // unit is the character in play, its own the one out of play; the characters swap, the units stay.
            bool selfOut = co::StorySplitSpectating();
            bool handOver = selfOut || (co::RemotePlayerSpectating() && !co::RemotePlayerAway());
            int own = Opt().character == PlayerCharacter::Billy ? 2 : 1;
            int oldChar = handOver ? own : CharacterOf(ctrl);
            int newChar = handOver ? 3 - own : CharacterOf(partner);
            int ourRoom = RoomOf(ctrl);
            bool apart = !handOver && peer.room != ourRoom;
            // Where single-player keeps the spectator's character in this split (the Centurion's cage), read while this
            // PC is still its spectator; after the swap it is the other player's, the AI partner there.
            float outPlace[3] = {}, outYaw = 0;
            bool outHasPlace = selfOut && SceneOf(partner) != nullptr &&
                               co::StorySpectatorPlace(static_cast<int>(SceneOf(partner)->mBaseRoom), outPlace, outYaw);
            char ourCode[16], peerCode[16];
            enhanced::FormatRoomCode(ourRoom, ourCode);
            enhanced::FormatRoomCode(peer.room, peerCode);
            if (!handOver && peer.character != newChar)
                enhanced::Log("coop: swap: the other PC hands over %s, our partner unit is %s", CharName(peer.character), CharName(newChar));
            // 1. A watch in one room ends (its camera target was the partner's). (A swap waits while this PC follows
            //    the other player across rooms: SwapConditions.)
            if (s_away.Mode() == enhanced::coop::spectate::AwayMode::Camera || s_away.Watching())
            {
                if (auto gi = ::game::game_info::sGameInfo::m_instance; gi != nullptr && gi->mCameraTarget == enhanced::coop::spectate::kCameraPartner)
                    gi->mCameraTarget = 0;
                if (s_away.Mode() == enhanced::coop::spectate::AwayMode::Camera)
                    s_away.Reset();
                enhanced::Log("coop: watch: back to our character (the swap)");
            }
            // 2. The session's character and every part that follows it.
            co::SetSessionCharacter(newChar == 2 ? PlayerCharacter::Billy : PlayerCharacter::Rebecca);
            if (s_swapCoordHost) // a reconnect gives the guest the character it plays now (protocol 16's HelloReply.character)
                net::SetGuestCharacter(newChar == 2 ? net::Character::Rebecca : net::Character::Billy);
            bool bags = co::SyncSwapCharacters();
            co::StorySetLocalCharacter(static_cast<uint8_t>(newChar));
            co::EnemySetLocalCharacter(static_cast<uint8_t>(newChar));
            // 3. The other player's states so far were of our new character: gone, and the puppet's mirrors with them.
            s_remote.Reset();
            s_struggleRelay.Reset();
            s_held.Reset();
            s_push.Reset();
            s_pushPresent = false;
            s_fade.Reset();
            s_appliedMotion1 = 0xFFFF;
            s_appliedWeapon = 0xFFFFFFFF;
            s_puppetLoad.Cancel(); // it waited for the old puppet, our character now
            s_puppetHpWritten = -1;
            s_puppetGrabPhase = 0;
            if (handOver)
            {
                SwapHandOver(players, peer, selfOut, outHasPlace ? outPlace : nullptr, outYaw, oldChar, newChar, now);
                return;
            }
            // 4. The unit we take over (the other player's puppet): shown, solid, opaque, out of the held mirror, with the
            //    other PC's life, poison and weapon.
            if (s_parkedByUs)
            {
                partner->setModelVisible(kHideParked, true);
                s_parkedByUs = false;
            }
            SetPuppetAlpha(partner, 1.0f);
            if (partner->mCollision & 1)
                partner->offCommonFlag(1);
            ReleaseHeld(partner, "swap");
            ResetDamageThink(partner, "(the swap)");
            partner->mLife = peer.hp > 0 ? peer.hp : 1;
            partner->mStatus = (partner->mStatus & ~1u) | (peer.status & 1u);
            if (peer.weapon != partner->mWeapon && game::ValidWeapon(peer.weapon))
            {
                s_localLoadUnit = partner;
                s_localLoadWho = "swap";
                s_localLoadAsInventory = false;
                WearLoaded(s_localLoad, partner, peer.weapon, s_localLoadWho);
            }
            // 5. Control, the way the game's zap changes it within a scene.
            ApplyCharacter(players);
            ctrl = players->mpControlled;
            partner = players->mpPartner;
            if (ctrl == nullptr || CharacterOf(ctrl) != newChar)
            {
                enhanced::Log("coop: swap: FAILED: the controlled unit is %s, not %s", ctrl != nullptr ? CharName(CharacterOf(ctrl)) : "none",
                             CharName(newChar));
                return;
            }
            // 6. Our new character where the other PC had it: here, or in its room after a warp.
            if (!apart)
            {
                for (int i = 0; i < 3; i++)
                    ctrl->mPos[i] = peer.pos[i];
                ctrl->setAngle(peer.yaw);
                FollowCameraTo(ctrl, "the swap, in one room");
            }
            else
            {
                s_swapPlace.has = true;
                s_swapPlace.room = peer.room;
                for (int i = 0; i < 3; i++)
                    s_swapPlace.pos[i] = peer.pos[i];
                s_swapPlace.yaw = peer.yaw;
                s_swapPlace.sinceMs = now;
                bool ok = enhanced::RequestRoomWarp(peer.room, 0);
                enhanced::Log("coop: swap: apart: into %s (warp %s), then to (%.1f, %.1f, %.1f)", peerCode, ok ? "requested" : "REFUSED", peer.pos[0],
                             peer.pos[1], peer.pos[2]);
                if (!ok)
                    s_swapPlace.has = false;
            }
            s_swapSettleUntilMs = now + kSwapSettleMs;
            s_swaps++;
            enhanced::Log("coop: swap %u done: this PC plays %s now (was %s; %s) at (%.1f, %.1f, %.1f) hp %d%s; the other player plays %s in %s; "
                         "bags %s",
                         s_swaps, CharName(newChar), CharName(oldChar), apart ? "apart" : "in one room", peer.pos[0], peer.pos[1], peer.pos[2],
                         static_cast<int>(ctrl->mLife), (ctrl->mStatus & 1) ? " poisoned" : "", CharName(oldChar), ourCode,
                         bags ? "follow their characters" : "NOT SWAPPED (a change was in flight)");
            CheckThinks(players, "after the swap of players");
        });
    }

    // Apart: once our new character's room is in, it goes where the other PC had it.
    void UpdateSwapPlace(::game::chara::sPlayer* players)
    {
        if (!s_swapPlace.has)
            return;
        auto ctrl = players->mpControlled;
        if (ctrl == nullptr || SceneOf(ctrl) == nullptr)
            return;
        uint32_t now = NowMs();
        int room = RoomOf(ctrl);
        if (room != s_swapPlace.room && enhanced::BaseRoom(room) != enhanced::BaseRoom(s_swapPlace.room))
        {
            if (now - s_swapPlace.sinceMs >= 15000)
            {
                enhanced::Log("coop: swap: apart: the warp didn't arrive in 15 s; our character stays where it is");
                s_swapPlace.has = false;
            }
            return;
        }
        for (int i = 0; i < 3; i++)
            ctrl->mPos[i] = s_swapPlace.pos[i];
        ctrl->setAngle(s_swapPlace.yaw);
        FollowCameraTo(ctrl, "the swap, apart: placed in its room");
        char code[16];
        enhanced::FormatRoomCode(room, code);
        enhanced::Log("coop: swap: apart: %s placed in %s at (%.1f, %.1f, %.1f) after %.2f s", CharName(CharacterOf(ctrl)), code, ctrl->mPos[0],
                     ctrl->mPos[1], ctrl->mPos[2], (now - s_swapPlace.sinceMs) / 1000.0f);
        s_swapPlace.has = false;
    }

    void SwapShowRefusal(sw::Refusal r)
    {
        s_swapLastRefusal = r;
        char text[96];
        std::snprintf(text, sizeof(text), "Can't swap characters: %s.", sw::RefusalText(r));
        enhanced::coop::InviteShowNote(text, 2.5f);
        const char* why = nullptr;
        if (r == sw::Refusal::Busy)
            enhanced::coop::SyncSwapReady(why);
        enhanced::Log("coop: swap: refused: %s%s%s (box shown)", sw::RefusalText(r), why != nullptr ? ": " : "", why != nullptr ? why : "");
    }

    // A step of the coordinator: sends, holds, the swap, a refusal.
    void ApplySwapStep(const sw::Step& s)
    {
        if (s.sendGo)
            SwapSend(sw::SwapMessage::Go, s.serial, s.refusal);
        if (s.sendReady)
            SwapSend(sw::SwapMessage::Ready, s.serial, s.refusal);
        if (s.sendCommit)
            SwapSend(sw::SwapMessage::Commit, s.serial, s.refusal); // our handover before our swap
        // The veil covers the handshake (veil.h): the swap runs under its frozen frame; no swap, it fades in.
        if (s.hold)
        {
            SwapHoldCharacters(true);
            VeilCover("the swap's handshake");
        }
        if (s.commit)
        {
            sw::Handover peer = s.peer;
            Veiled("the swap", [peer] {
                SwapHoldCharacters(false);
                SwapCommit(peer);
            });
            s_swapHold.Spend();
        }
        else if (s.release)
        {
            SwapHoldCharacters(false);
            VeilCancel("the swap didn't happen");
        }
        // Released: the other player let go; nothing to show, our request goes on.
        if (s.refused && s.refusal != sw::Refusal::Released)
        {
            SwapShowRefusal(s.refusal);
            s_swapHold.Spend();
        }
        // A refusal that waits: no box, both requests stay (logged when the reason changes).
        if (s.waiting && s.refusal != s_swapWaitLogged)
        {
            enhanced::Log("coop: swap: waits (no box, the requests stay): %s", sw::RefusalText(s.refusal));
            s_swapWaitLogged = s.refusal;
        }
        if (s.commit || s.refused)
            s_swapWaitLogged = sw::Refusal::None;
    }

    // Our side's answer: our own conditions, or Released when this player let go meanwhile.
    sw::Refusal SwapLocalRefusal()
    {
        if (!s_swapHold.Requesting())
            return sw::Refusal::Released;
        return sw::Evaluate(SwapConditions());
    }

    void HandleSwapMessage(const SwapInMessage& in, uint32_t now)
    {
        auto type = static_cast<sw::SwapMessage>(in.type);
        sw::Message m;
        if (!sw::Decode(type, in.payload.data(), in.payload.size(), m))
        {
            enhanced::Log("coop: swap: a malformed message 0x%03X (%zu bytes) dropped", in.type, in.payload.size());
            return;
        }
        enhanced::Log("coop: swap: %s %u received (%s)", type == sw::SwapMessage::Go ? "SwapGo" : type == sw::SwapMessage::Ready ? "SwapReady" : "SwapCommit",
                     m.serial, m.refusal == sw::Refusal::None ? "ok" : sw::RefusalText(m.refusal));
        sw::Step s;
        switch (type)
        {
        case sw::SwapMessage::Go:
        {
            bool want = s_swapHold.Requesting();
            s = s_swapCoord.OnGo(m, want, want ? sw::Evaluate(SwapConditions()) : sw::Refusal::Released, now);
            break;
        }
        case sw::SwapMessage::Ready:
            s = s_swapCoord.OnReady(m, SwapLocalRefusal(), now);
            break;
        case sw::SwapMessage::Commit:
            s = s_swapCoord.OnCommit(m);
            break;
        }
        ApplySwapStep(s);
    }

    void SetLine(char (&dst)[48], const char* src)
    {
        std::snprintf(dst, sizeof(dst), "%s", src);
    }

    // The labels: "Spectating <name>" at the top centre (breathing), the swap requests at the top right (fading).
    void UpdateSwapOverlay(uint32_t now, bool session, bool remoteWant)
    {
        using enhanced::debugdraw::Anchor;
        sw::LabelInputs in;
        in.session = session;
        // A spectate kept only by a want that just ended (SpectateStop) stops in UpdateAway, after this: no "Spectating"
        // in between.
        in.watching = WatchingOther() && (s_away.Watching() || s_spectateCalled);
        enhanced::coop::StoryLabelInputs(in.storyOn, in.storySpectating, in.flagsSpectating);
        // A together door (story_glue.cpp): "Waiting for <name>" while this player is ready there (with the cancel hint
        // at the top right), "<name> is waiting for you" while the other one is; the same breathing label.
        int door = session ? enhanced::coop::StoryDoorLabel() : 0;
        bool spectating = sw::LabelWanted(in) || door != 0;
        bool fromFlags = spectating && !in.storyOn && !in.watching && door == 0;
        EnhancedDebugState.labelInputs = (in.session ? 1 : 0) | (in.storySpectating ? 2 : 0) | (in.watching ? 4 : 0) |
                                         (in.storyOn ? 8 : 0) | (spectating ? 16 : 0) | (in.flagsSpectating ? 32 : 0);
        if (fromFlags != s_labelFromFlags)
        {
            if (fromFlags)
                enhanced::Log("coop: overlay: no story session (a resync or the join load): the label follows the split roles the flags give");
            s_labelFromFlags = fromFlags;
        }
        if (spectating)
        {
            char text[48];
            // A together door's text; a caller's label (SpectateStart: "Waiting for %s") while its spectate is the one on.
            bool called = door == 0 && s_spectateCalled && in.watching && !s_away.Watching() && s_spectateLabel[0] != '\0';
            if (door == 1)
                std::snprintf(text, sizeof(text), "Waiting for %s", OtherName(now));
            else if (door == 2)
                std::snprintf(text, sizeof(text), "%s is waiting for you", OtherName(now));
            else
                std::snprintf(text, sizeof(text), called ? s_spectateLabel : "Spectating %s", OtherName(now));
            if (std::strcmp(text, s_labelText) != 0 || !s_labelFade.Visible())
            {
                if (!s_labelFade.Visible())
                    s_labelSinceMs = now;
                if (door == 1)
                    enhanced::Log("coop: overlay: the label shows \"Waiting for <the other player's name>\" at the top centre, \"Esc / B: cancel\" at the top right");
                else if (door == 2)
                    enhanced::Log("coop: overlay: the label shows \"<the other player's name> is waiting for you\" at the top centre");
                else if (called)
                    enhanced::Log("coop: overlay: the label shows \"%s\" at the top centre (SpectateStart)", s_spectateLabel);
                else
                    enhanced::Log("coop: overlay: the label shows \"Spectating <the other player's name>\" at the top centre (%s)",
                                 in.watching ? "watching" : fromFlags ? "spectating, from the flags" : "spectating");
            }
            SetLine(s_labelText, text);
        }
        float labelFade = s_labelFade.Update(spectating, now);
        float labelAlpha = labelFade * sw::PulseAlpha(now - s_labelSinceMs);
        if (!spectating && labelFade == 0.0f && s_labelText[0] != '\0')
        {
            enhanced::Log("coop: overlay: the label faded out");
            s_labelText[0] = '\0';
        }
        enhanced::debugdraw::SetOverlay(0, s_labelText, Anchor::TopCentre, labelAlpha, 0xFFFFFF);
        // The together door's cancel hint while this player is ready there.
        float hintAlpha = s_doorHintFade.Update(door == 1, now);
        enhanced::debugdraw::SetOverlay(3, hintAlpha > 0.0f ? "Esc / B: cancel" : "", Anchor::TopRight, hintAlpha, 0xFFFFFF);

        bool localWant = session && s_swapHold.Requesting();
        if (localWant)
        {
            if (s_swapLocalText[0] == '\0' || !s_swapLocalFade.Visible())
                enhanced::Log("coop: overlay: the swap request shows at the top right (this player)");
            SetLine(s_swapLocalText, "You want to swap characters");
        }
        float localAlpha = s_swapLocalFade.Update(localWant, now);
        if (!localWant && localAlpha == 0.0f && s_swapLocalText[0] != '\0')
        {
            enhanced::Log("coop: overlay: this player's swap request faded out");
            s_swapLocalText[0] = '\0';
        }
        remoteWant = session && remoteWant;
        if (remoteWant)
        {
            char text[48];
            std::snprintf(text, sizeof(text), "%s wants to swap characters", OtherName(now));
            if (s_swapRemoteText[0] == '\0' || !s_swapRemoteFade.Visible())
                enhanced::Log("coop: overlay: the other player's swap request shows at the top right");
            SetLine(s_swapRemoteText, text);
        }
        float remoteAlpha = s_swapRemoteFade.Update(remoteWant, now);
        if (!remoteWant && remoteAlpha == 0.0f && s_swapRemoteText[0] != '\0')
        {
            enhanced::Log("coop: overlay: the other player's swap request faded out");
            s_swapRemoteText[0] = '\0';
        }
        enhanced::debugdraw::SetOverlay(1, s_swapRemoteText, Anchor::TopRight, remoteAlpha, 0xFFD27F, true);
        enhanced::debugdraw::SetOverlay(2, s_swapLocalText, Anchor::TopRight, localAlpha, 0xFFFFFF, true);

        auto& d = EnhancedDebugState;
        std::memcpy(d.label, s_labelText, sizeof(d.label));
        d.labelAlpha = labelAlpha;
        d.swapHold = static_cast<int32_t>(s_swapHold.Current());
        d.swapStage = static_cast<int32_t>(s_swapCoord.Current());
        d.swaps = s_swaps;
        std::memcpy(d.swapLocal, s_swapLocalText, sizeof(d.swapLocal));
        d.swapLocalAlpha = localAlpha;
        std::memcpy(d.swapRemote, s_swapRemoteText, sizeof(d.swapRemote));
        d.swapRemoteAlpha = remoteAlpha;
        d.lastRefusal = static_cast<int32_t>(s_swapLastRefusal);
        d.character = Opt().character == PlayerCharacter::Billy ? 2 : Opt().character == PlayerCharacter::Rebecca ? 1 : 0;
        d.spectateCalled = s_spectateCalled ? 1 : 0;
    }

    void UpdateSwap()
    {
        namespace co = enhanced::coop;
        uint32_t now = NowMs();
        bool host = co::GetConfig().role == net::Role::Host;
        bool session = co::GetConfig().session && NetPartner() && net::GetState() == net::State::Connected;
        if (host != s_swapCoordHost)
        {
            s_swapCoord.SetHost(host);
            s_swapCoordHost = host;
        }
        s_swapShortPress = s_swapStopWatch = false;
        if (!session)
        {
            if (s_swapCoord.Reset() || s_swapHolding)
                SwapHoldCharacters(false);
            s_swapHold.Reset();
            s_swapInbox.clear();
            s_remoteWantLogged = false;
            UpdateSwapOverlay(now, false, false);
            return;
        }
        // The button counts in every frame of a game (not the title or a load): held through a cutscene, a menu or a
        // door it asks, and the check says why it can't be now (the watch's short press needs the main phase itself).
        bool inGame = co::SyncArea() == 3;
        bool held = SwitchCharacterHeld(now);
        auto hs = s_swapHold.Update(held, inGame, now);
        s_swapShortPress = hs.shortPress;
        s_swapStopWatch = hs.requestStart;
        if (hs.requestStart)
        {
            // This player's own side first: a refusal that lasts at once (no indicator); one that passes by itself
            // (a menu, a door, the other player's menu...) shows nothing: the request shows on both screens and waits.
            auto r = sw::Evaluate(SwapConditions());
            enhanced::Log("coop: swap: this player held the switch-character button for %u ms: asks to swap characters%s%s",
                         sw::kHoldMs, r == sw::Refusal::None ? "" : sw::Waits(r) ? "; waits: " : ", refused here: ",
                         r == sw::Refusal::None ? "" : sw::RefusalText(r));
            s_swapWaitLogged = sw::Waits(r) ? r : sw::Refusal::None;
            if (r != sw::Refusal::None && !sw::Waits(r))
            {
                SwapShowRefusal(r);
                s_swapHold.Spend();
            }
        }
        if (hs.requestEnd)
        {
            enhanced::Log("coop: swap: %s: the request is cancelled", inGame ? "this player pressed the button again" : "out of the game");
            s_swapWaitLogged = sw::Refusal::None;
        }
        bool remoteWant = NetAlive() && (s_remote.Latest().flags & game::kStateSwapWant) != 0;
        if (remoteWant != s_remoteWantLogged)
        {
            enhanced::Log("coop: swap: the other player %s", remoteWant ? "asks to swap characters" : "no longer asks to swap");
            s_remoteWantLogged = remoteWant;
        }
        // Swap messages in order with the shared state's (a bag change sent before a Go applies before it).
        while (!s_swapInbox.empty() && co::SyncInboxPassed(s_swapInbox.front().ticket))
        {
            SwapInMessage in = std::move(s_swapInbox.front());
            s_swapInbox.erase(s_swapInbox.begin());
            HandleSwapMessage(in, now);
        }
        bool localWant = s_swapHold.Requesting();
        sw::Refusal r = localWant && host && remoteWant ? sw::Evaluate(SwapConditions()) : sw::Refusal::None;
        ApplySwapStep(s_swapCoord.Frame(localWant, remoteWant, r, now));
        // Held every frame of the handshake, as spectate holds it (P5): a hold let go elsewhere (spectate's) doesn't end it.
        if (s_swapHolding)
            enhanced::Guarded([] {
                if (auto gu = ::game::unit::sGameUnit::mpInstance)
                    gu->holdLine(::game::unit::sGameUnit::kCharaLine, true);
            });
        UpdateSwapOverlay(now, true, remoteWant);
    }

    void LogState(::game::chara::sPlayer* players)
    {
        auto gs = ::game::game_info::sGameInfo::m_instance;
        uint32_t flags = gs != nullptr ? gs->mFlags : 0;
        if (flags != s_lastGameFlags)
        {
            enhanced::Log("coop: game-state flags 0x%08X (bit 14 %s)", flags, (flags & 0x4000) ? "SET" : "clear");
            s_lastGameFlags = flags;
        }
        if (Opt().stateLog <= 0 || s_frame % static_cast<uint32_t>(Opt().stateLog) != 0)
            return;
        auto ctrl = players->mpControlled;
        auto partner = players->mpPartner;
        if (ctrl == nullptr)
            return;
        char room[16];
        enhanced::FormatRoomCode(RoomOf(ctrl), room);
        auto gameUnit = ::game::unit::sGameUnit::mpInstance;
        enhanced::Log("coop: state f=%u pause=0x%04X %s %s pos=(%.1f,%.1f,%.1f) yaw=%.1f motion=0x%04X m+4=%.3f hp=%d team=%u"
                     " partner=%s pos=(%.1f,%.1f,%.1f) motion=0x%04X",
                     s_frame, gameUnit != nullptr ? gameUnit->mPauseModes : 0xFFFFu,
                     CharacterOf(ctrl) == 2 ? "billy" : "rebecca", room, ctrl->mPos[0],
                     ctrl->mPos[1], ctrl->mPos[2], YawOf(ctrl) * 57.29578f,
                     ctrl->mMotion0, ctrl->mFrame0,
                     ctrl->mLife, players->mTeamMode,
                     partner != nullptr ? (CharacterOf(partner) == 2 ? "billy" : "rebecca") : "none",
                     partner != nullptr ? partner->mPos[0] : 0.0f,
                     partner != nullptr ? partner->mPos[1] : 0.0f,
                     partner != nullptr ? partner->mPos[2] : 0.0f,
                     partner != nullptr ? partner->mMotion0 : 0);
    }

    // --- M16: the inventory and the map in co-op (menu_pause.h) -----------------------------------

    const char* MenuName(enhanced::coop::menu::Kind k)
    {
        namespace menu = enhanced::coop::menu;
        return k == menu::Kind::Map       ? "map"
               : k == menu::Kind::Pause   ? "pause menu"
               : k == menu::Kind::Message ? "message"
               : k == menu::Kind::Save    ? "save screen"
                                          : "inventory";
    }

    // The pause menu running on (menu::Kind::Pause): this code turned pause mode 6 off under it. The game reads mode 6 as
    // "the pause menu is open" in four places; those calls are hooked so they still see it open:
    //   * sGamePause::isGamePause at sRoomControl::move (the room's phases stay stopped, as under a running inventory),
    //     the play time (stops) and the title return (closes the menu);
    //   * sGamePause::disableGamePause tests mode 6 before it closes anything (the menu's own close, the title return
    //     and the save screen's): mode 6 goes back on first, and the game's close turns it off.
    constexpr uintptr_t kIsGamePause = 0x6014B0;
    constexpr uintptr_t kIsGamePauseSites[] = {0x40230A, 0x59D5A0, 0x610BF0};
    constexpr uintptr_t kDisableGamePause = 0x600F10;
    constexpr uintptr_t kDisableGamePauseSites[] = {0x402335, 0x5D3BDE, 0x601778};
    constexpr int kPauseMenuMode = 6;
    bool s_pauseMenuRunning;

    bool __fastcall Hook_IsGamePause(::game::pause::sGamePause* pause, void*)
    {
        return pause->isGamePause() || s_pauseMenuRunning;
    }

    void __fastcall Hook_DisableGamePause(::game::pause::sGamePause* pause, void*)
    {
        if (s_pauseMenuRunning)
        {
            s_pauseMenuRunning = false;
            enhanced::Guarded([&]
            {
                if (auto gu = ::game::unit::sGameUnit::mpInstance)
                    gu->setPauseType(kPauseMenuMode, 1);
            });
        }
        pause->disableGamePause();
    }

    // The menu player's controls (menu::Step::blockPad, s_menuPadBlock): while a menu is open, player 1's controls as the
    // players' own logic asks for them (Hook_PlayerLogicPad: the think, the Action triggers, the room's menu keys) are
    // the no-input pad. The game's slot (sGamePad +0xC24) is left alone: until 16 Dec 2026 (session feedback, item 5)
    // the no-input pad, an object inside sGamePad, was put in the slot, and the game deleted it as its own when the
    // Controls page rebuilt the controls and when the game closed (heap corruption: the guest's game closed ~2 s after
    // leaving the Controls page, or when its window was closed with a menu open).
    void SetMenuPadBlock(bool on)
    {
        if (on && !s_menuPadBlock)
            s_menuPadBlocks++;
        s_menuPadBlock = on;
    }

    // Every late frame: in an inventory or map opened over the room's main phase, pause modes 7 and 8
    // follow the co-op rule; a running menu takes in and applies the messages as a playable frame does
    // (the shared state, enemies, hits, grabs, and the puppet); an interrupt pauses and closes it.
    void UpdateMenuPause()
    {
        namespace menu = enhanced::coop::menu;
        menu::Frame f;
        ::game::chara::sPlayer* players = nullptr;
        int localRoom = -1, depth = -1, below = -1, phase = -1;
        bool ok = enhanced::Guarded([&]
        {
            auto rc = ::game::room::sRoomControl::m_instance;
            players = Players();
            if (rc == nullptr || players == nullptr)
                return;
            const auto& phases = rc->mPhases;
            phase = phases.mPhase;
            depth = phases.mDepth;
            below = depth >= 1 && depth <= 8 ? phases.mStack[depth - 1] : -1;
            auto subMenu = ::game::gui::sSubMenu::m_instance;
            int subMode = subMenu != nullptr ? subMenu->mMode : menu::kSubMenuClosed;
            auto pauseMenu = ::game::pause::sGamePause::m_instance;
            f.menu = menu::KindOf(phase, below, subMode != menu::kSubMenuClosed, pauseMenu != nullptr && pauseMenu->isMenuOpen());
            auto local = players->mpControlled;
            if (f.menu == menu::Kind::None || local == nullptr)
            {
                f.menu = menu::Kind::None;
                return;
            }
            localRoom = RoomOf(local);
            f.hp = local->mLife;
            if (auto think = local->mpThink)
            {
                f.thinkState = think->mState;
                f.thinkSub = think->mSub;
            }
            bool session = enhanced::coop::GetConfig().session;
            f.otherHere = session && NetPartner() &&
                          menu::OtherPlayerHere(NetAlive(), localRoom, NetAlive() ? s_remote.Latest().room : -1, enhanced::coop::RemotePlayerSpectating());
            f.gameOverPending = session && enhanced::coop::SyncRemoteGameOverPending();
            f.spectating = session && enhanced::coop::StorySpectating();
        });
        if (!ok)
            return;
        uint32_t now = NowMs();
        auto before = s_menuPause.Menu();
        auto st = s_menuPause.Update(f, now);
        auto kind = f.menu != menu::Kind::None ? f.menu : before;
        SetMenuPadBlock(st.blockPad && enhanced::coop::GetConfig().session);
        // The pause menu is no running menu of the rule any more (closed by a path that doesn't test mode 6, or the
        // room left its main phase under it): mode 6 back on if it is still open, so its own close finds it.
        if (f.menu != menu::Kind::Pause && s_pauseMenuRunning)
            enhanced::Guarded([&]
            {
                s_pauseMenuRunning = false;
                auto pause = ::game::pause::sGamePause::m_instance;
                auto gu = ::game::unit::sGameUnit::mpInstance;
                if (pause != nullptr && pause->isMenuOpen() && gu != nullptr)
                    gu->setPauseType(kPauseMenuMode, 1);
            });
        if (st.setPause)
            enhanced::Guarded([&]
            {
                auto gu = ::game::unit::sGameUnit::mpInstance;
                if (gu == nullptr)
                    return;
                if (kind == menu::Kind::Pause)
                {
                    bool on = (gu->mPauseModes >> kPauseMenuMode & 1) != 0;
                    if (on != st.pause)
                        gu->setPauseType(kPauseMenuMode, st.pause ? 1 : 0);
                    s_pauseMenuRunning = !st.pause;
                    return;
                }
                for (int mode : kMenuPauseModes)
                {
                    if ((menu::PauseModesOf(kind) >> mode & 1) == 0)
                        continue;
                    bool on = (gu->mPauseModes >> mode & 1) != 0;
                    if (on != st.pause)
                    {
                        gu->setPauseType(mode, st.pause ? 1 : 0);
                        s_menuPausedByUs = st.pause;
                    }
                }
            });
        // Safety net: a pause this code turned on must not outlive the menu (the phase's leave turns the
        // modes off only when the sub-menu closes; see menu::KindOf). Two main-phase frames with modes 7
        // or 8 still on after our own pause: off.
        if (f.menu == menu::Kind::None && s_menuPausedByUs)
            enhanced::Guarded([&]
            {
                auto gu = ::game::unit::sGameUnit::mpInstance;
                uint32_t mask = gu != nullptr ? gu->mPauseModes : 0;
                if ((mask & menu::kMenuModes) == 0 || phase != menu::kPhaseMain)
                {
                    s_menuStaleFrames = 0;
                    if ((mask & menu::kMenuModes) == 0)
                        s_menuPausedByUs = false;
                    return;
                }
                if (++s_menuStaleFrames < 2)
                    return;
                for (int mode : kMenuPauseModes)
                    if ((mask >> mode & 1) != 0)
                        gu->setPauseType(mode, 0);
                s_menuPausedByUs = false;
                s_menuStaleFrames = 0;
                enhanced::Log("coop: menu: pause modes 7/8/12 were still on in the main phase after the menu (mask 0x%X): turned off", mask);
            });
        auto& L = s_menuLog;
        size_t enemyInbox = enhanced::coop::EnemyInboxCount(), syncInbox = enhanced::coop::SyncInboxCount();
        if (st.opened)
        {
            L = MenuLog{};
            L.openedMs = L.lastLogMs = L.lastMs = now;
            char code[16];
            enhanced::FormatRoomCode(localRoom, code);
            enhanced::Log("coop: menu: %s opened in %s (phase %d over %d, depth %d): %s; enemy inbox %zu, sync inbox %zu", MenuName(kind), code, phase,
                below, depth,
                st.pause ? (s_menuPause.GetPolicy() == menu::Policy::Always ? "paused (bot: always)" : "paused (no other player in this room)")
                         : (s_menuPause.GetPolicy() == menu::Policy::Never ? "the game runs on (bot: never)"
                                                                           : "the game runs on (the other player is in this room)"),
                enemyInbox, syncInbox);
        }
        if (f.menu != menu::Kind::None)
        {
            uint32_t dt = now - L.lastMs;
            L.lastMs = now;
            if (!st.opened)
                (st.pause ? L.pausedMs : L.liveMs) += dt;
            if (enemyInbox > L.enemyInboxMax)
                L.enemyInboxMax = enemyInbox;
            if (syncInbox > L.syncInboxMax)
                L.syncInboxMax = syncInbox;
        }
        if (st.pauseChanged && !st.opened && !st.interrupted)
            enhanced::Log("coop: menu: %s: %s", MenuName(kind),
                st.pause ? "the other player left this room: paused" : "the other player came into this room: the game runs on");
        if (st.interrupted && s_menuPause.Latched() == menu::Interrupt::Spectating)
            enhanced::Log("coop: menu: %s: this player spectates (the controlled character is the other player's, its bag and map): closing it (Esc)", MenuName(kind));
        else if (st.interrupted)
        {
            auto why = s_menuPause.Latched();
            if (why == menu::Interrupt::GameOver)
                enhanced::Log("coop: menu: %s: the other player died (life %d, think %d/%d): the game over starts from the menu (running)",
                    MenuName(kind), f.hp, f.thinkState, f.thinkSub);
            else
                enhanced::Log("coop: menu: %s: %s (life %d, think %d/%d): paused, closing it (Esc); the %s plays once it is closed", MenuName(kind),
                    why == menu::Interrupt::Death ? "our player died in it" : "an enemy grabbed our player", f.hp, f.thinkState, f.thinkSub,
                    menu::InterruptName(why));
        }
        if (st.startGameOver)
            enhanced::Guarded([&] { enhanced::coop::SyncStartRemoteGameOver(" from the menu"); });
        if (st.pressEsc)
            enhanced::coop::StoryPressEsc(s_menuPause.ClosePresses() == 1 ? "M16: closing the menu" : "M16: closing the menu (again)");
        if (st.live && enhanced::coop::GetConfig().session)
        {
            L.liveFrames++;
            enhanced::Guarded([&]
            {
                if (players != nullptr && NetPartner() && !enhanced::coop::StorySpectating())
                    ReconcilePuppet(players);
            });
        }
        if ((st.live || ((f.menu == menu::Kind::SubScreen || f.menu == menu::Kind::Map) &&
                         s_menuPause.Latched() == menu::Interrupt::None)) &&
            enhanced::coop::GetConfig().session)
            enhanced::coop::SyncOnMenu(st.live);
        if ((f.menu == menu::Kind::Map || f.menu == menu::Kind::SubScreen) && enhanced::coop::GetConfig().session)
            enhanced::Guarded([&] { UpdatePartnerMarker(); });
        // The game normally draws the bags on open or after a local command. Mirror incoming
        // changes into the open screen using the same drawing functions as its own commands.
        enhanced::Guarded([&]
        {
            using ::game::chara::cBaggage;
            static cBaggage drawn[2];
            static ::game::gui::uGUISubMenu* previous;
            auto subMenu = ::game::gui::sSubMenu::m_instance;
            auto items = ::game::chara::sItem::m_instance;
            auto gui = subMenu != nullptr && subMenu->mMode == 6 ? subMenu->mpGUI : nullptr;
            if (f.menu == menu::Kind::SubScreen && enhanced::coop::GetConfig().session && gui != nullptr && gui->statusReady())
                gui->setupPlayerStatus();
            if (f.menu != menu::Kind::SubScreen || !enhanced::coop::SyncActive() || gui == nullptr ||
                !gui->statusReady() || gui->mScreen != 0 || gui->mpPickupItem != nullptr || items == nullptr)
            {
                previous = nullptr;
                return;
            }
            static int lastBlock = -1;
            if (previous != gui)
                lastBlock = -1;
            if (previous != gui || std::memcmp(drawn, items->mBags, sizeof(drawn)) != 0)
            {
                int own = players != nullptr && CharacterOf(players->mpControlled) == 2 ? 1 : 0;
                auto slotChanged = [&](int character, int slot)
                {
                    return slot >= 0 && slot < 6 && std::memcmp(&drawn[character].mSlots[slot],
                        &items->mBags[character].mSlots[slot], sizeof(cBaggage::Slot)) != 0;
                };
                bool staleDivision = previous == gui && gui->mState == 8 &&
                    (slotChanged(own, gui->mMainCursor) || slotChanged(1 - own, gui->mPartnerCursor));
                if (previous == gui)
                {
                    bool changed[2] = {std::memcmp(&drawn[0], &items->mBags[0], sizeof(cBaggage)) != 0,
                                       std::memcmp(&drawn[1], &items->mBags[1], sizeof(cBaggage)) != 0};
                    enhanced::Log("coop: menu: inventory redrawn (state %d): %s%s%s changed%s", gui->mState, changed[0] ? "Rebecca's bag" : "",
                        changed[0] && changed[1] ? " and " : "", changed[1] ? "Billy's bag" : "",
                        staleDivision ? "; the stack division's slot changed: back to the Exchange choice" : "");
                }
                previous = gui;
                std::memcpy(drawn, items->mBags, sizeof(drawn));
                if (staleDivision)
                    gui->cancelDivision();
                else if (gui->mState == 8)
                    gui->setupItemBagOnDivide();
                else
                    gui->setupItemBag();
            }
            // The game sets the permits once, when the screen opens: Exchange then stayed as it was at that moment (the
            // other player a step away, or busy for a frame), however close the two came while it was open.
            gui->setupPermit();
            if (gui->mExchangeBlock != lastBlock)
            {
                enhanced::Log("coop: menu: inventory: Exchange %s (permit check 8: %d)", gui->mExchangeBlock == 0 ? "offered" : "not offered",
                    gui->mExchangeBlock);
                lastBlock = gui->mExchangeBlock;
            }
        });
        if (f.menu != menu::Kind::None && now - L.lastLogMs >= 2000)
        {
            L.lastLogMs = now;
            enhanced::Log("coop: menu: %s open %.1f s (%s): enemy inbox %zu (max %zu), sync inbox %zu, life %d", MenuName(kind), (now - L.openedMs) / 1000.0f,
                st.pause ? "paused" : "running", enemyInbox, L.enemyInboxMax, syncInbox, f.hp);
        }
        if (st.closed)
            enhanced::Log("coop: menu: %s closed after %.1f s (paused %.1f s, running %.1f s, %u running frames); enemy inbox max %zu, now %zu; "
                "sync inbox max %zu, now %zu",
                MenuName(before), (now - L.openedMs) / 1000.0f, L.pausedMs / 1000.0f, L.liveMs / 1000.0f, L.liveFrames, L.enemyInboxMax,
                enemyInbox, L.syncInboxMax, syncInbox);
    }
}

namespace enhanced::coop
{
    uint32_t CoopClockMs()
    {
        static const LARGE_INTEGER s_freq = [] {
            LARGE_INTEGER f{};
            QueryPerformanceFrequency(&f);
            return f;
        }();
        LARGE_INTEGER c{};
        QueryPerformanceCounter(&c);
        uint64_t t = static_cast<uint64_t>(c.QuadPart), f = static_cast<uint64_t>(s_freq.QuadPart);
        uint64_t ms = t / f * 1000 + t % f * 1000 / f;
        static const uint64_t s_first = ms; // the first reading in this process (thread-safe init)
        return ClockMs(ms, s_first);
    }

    bool MenuPadBlocked() { return s_menuPadBlock; }

    bool s_gameHooksIn;
    bool s_sessionPatchesIn;

    void ApplySessionPatches(bool on)
    {
        if (on == s_sessionPatchesIn)
            return;
        int n = 0;
        for (const auto& bp : kZapPatches)
        {
            const uint8_t* from = on ? bp.expected : bp.replacement;
            const uint8_t* to = on ? bp.replacement : bp.expected;
            bool match = std::memcmp(reinterpret_cast<const void*>(bp.address), from, bp.size) == 0;
            bool ok = match && WriteMemory(reinterpret_cast<void*>(bp.address), to, bp.size);
            n += ok ? 1 : 0;
            if (!ok || on)
                Log("coop: patch 0x%08X (%s) %s: %s", static_cast<unsigned>(bp.address), bp.what, on ? "in" : "out",
                    ok ? "ok" : match ? "write failed" : "unexpected bytes, skipped");
        }
        if (!on)
            Log("coop: zap patches out (%d/%zu): changing characters works again", n, sizeof(kZapPatches) / sizeof(kZapPatches[0]));
        s_sessionPatchesIn = on;
    }

    void InstallGameHooks()
    {
        if (!Enabled())
            return;
        if (s_gameHooksIn)
        {
            // M19: a session after one that ended: the hooks are in; only the byte patches went out.
            if (Opt().blockZap)
                ApplySessionPatches(true);
            s_menuPause.SetPolicy(menu::Policy::Coop);
            Log("coop: game hooks in from an earlier session (they did nothing in between)");
            return;
        }
        s_gameHooksIn = true;
        {
            int n = 0;
            for (auto site : kDemoEndCutCallSites)
                n += PatchCallTo(site, kChangeCamera, reinterpret_cast<void*>(&Hook_DemoEndCameraCut)) ? 1 : 0;
            int start = PatchCallTo(kLoadCutAfterCall, kLoadCutAfter, reinterpret_cast<void*>(&Hook_LoadCutAfter)) ? 1 : 0;
            Log("coop: demo end camera cut call sites hooked: %d/%zu, the room start's %d/1", n, sizeof(kDemoEndCutCallSites) / sizeof(uintptr_t),
                start);
        }
        if (Opt().character != PlayerCharacter::Keep || Opt().blockZap)
        {
            int n = 0;
            for (auto site : kPlayerChangeCallSites)
                n += PatchCallTo(site, kPlayerChange, reinterpret_cast<void*>(&Hook_PlayerChange)) ? 1 : 0;
            Log("coop: playerChange call sites hooked: %d/%zu", n, sizeof(kPlayerChangeCallSites) / sizeof(uintptr_t));
        }
        if (Opt().blockZap)
        {
            int n = 0;
            for (auto site : kPushPhaseChangeCallSites)
                n += PatchCallTo(site, kPushPhase, reinterpret_cast<void*>(&Hook_PushPhaseChange)) ? 1 : 0;
            Log("coop: phase 9 (Change) call sites hooked: %d/%zu", n,
                sizeof(kPushPhaseChangeCallSites) / sizeof(uintptr_t));
            n = 0;
            for (auto site : kSetPlayerTraceCallSites)
                n += PatchCallTo(site, kSetPlayerTrace, reinterpret_cast<void*>(&Hook_SetPlayerTrace)) ? 1 : 0;
            Log("coop: setPlayerTrace call sites hooked: %d/%zu", n, sizeof(kSetPlayerTraceCallSites) / sizeof(uintptr_t));
            ApplySessionPatches(true);
        }
        if (Opt().partner != PartnerMode::Ai)
        {
            auto slot = reinterpret_cast<void**>(kSubThinkUpdatePadSlot);
            if (reinterpret_cast<uintptr_t>(*slot) == kSubThinkUpdatePad)
            {
                void* hook = reinterpret_cast<void*>(&Hook_SubThinkUpdatePad);
                Log("coop: cPlayerSubThink think hook: %s", WriteMemory(slot, &hook, sizeof(hook)) ? "ok" : "failed");
            }
            else
                Log("coop: unexpected cPlayerSubThink vtable; puppet off");
            if (Opt().puppetNoDamage)
            {
                int n = 0;
                for (auto slotAddr : kOnHitSlots)
                {
                    auto dslot = reinterpret_cast<void**>(slotAddr);
                    if (reinterpret_cast<uintptr_t>(*dslot) != kOnHit)
                        continue;
                    void* hook = reinterpret_cast<void*>(&Hook_OnHit);
                    n += WriteMemory(dslot, &hook, sizeof(hook)) ? 1 : 0;
                }
                Log("coop: player damage slots hooked: %d/4", n);
            }
        }
        if (Opt().partner == PartnerMode::Network)
        {
            // The players' push-out (player_push.h): the puppet's own push-out and put-back are off.
            int paused = 0, closes = 0;
            for (auto site : kIsGamePauseSites)
                paused += PatchCallTo(site, kIsGamePause, reinterpret_cast<void*>(&Hook_IsGamePause)) ? 1 : 0;
            for (auto site : kDisableGamePauseSites)
                closes += PatchCallTo(site, kDisableGamePause, reinterpret_cast<void*>(&Hook_DisableGamePause)) ? 1 : 0;
            Log("coop: pause menu (running under the menu rule): isGamePause sites %d/3, disableGamePause sites %d/3", paused, closes);
            bool a = PatchCallTo(kPushOutCall, kPushOut, reinterpret_cast<void*>(&Hook_PushOut));
            bool b = PatchCallTo(kCheckObjAtariCall, kCheckObjAtari, reinterpret_cast<void*>(&Hook_CheckObjAtari));
            Log("coop: chara push-out hook %s, put-back hook %s", a ? "ok" : "failed", b ? "ok" : "failed");
        }
        if (Opt().partner == PartnerMode::Network)
        {
            // A player who controls no character (spectating, or watching the other one), and a player in a menu: its
            // keys stay out of the players' logic (Hook_PlayerLogicPad).
            using ::game::pad::sGamePad;
            int n = 0;
            for (auto site : sGamePad::kPlayerLogicCalls)
                n += RedirectBranch(site, kCallRel32, sGamePad::kGetPlayerPad, CodeAddress(&Hook_PlayerLogicPad)) ? 1 : 0;
            Log("coop: the players' pad calls hooked (no keys for a player without a character or in a menu): %d/%zu", n,
                sizeof(sGamePad::kPlayerLogicCalls) / sizeof(sGamePad::kPlayerLogicCalls[0]));
        }
        if (Opt().partner == PartnerMode::Network && Opt().story)
        {
            auto slot = reinterpret_cast<void**>(kThinkUpdatePadSlot);
            if (reinterpret_cast<uintptr_t>(*slot) == kThinkUpdatePad)
            {
                void* hook = reinterpret_cast<void*>(&Hook_ThinkUpdatePad);
                Log("coop: cPlayerThink think hook (spectating): %s", WriteMemory(slot, &hook, sizeof(hook)) ? "ok" : "failed");
            }
            else
                Log("coop: unexpected cPlayerThink vtable; spectating off");
        }
        if (Opt().background)
        {
            HANDLE t = CreateThread(nullptr, 0, BackgroundThread, nullptr, 0, nullptr);
            if (t != nullptr)
                CloseHandle(t);
        }
        if (Opt().flagWatch)
        {
            HANDLE t = CreateThread(nullptr, 0, FlagWatchThread, nullptr, 0, nullptr);
            if (t != nullptr)
                CloseHandle(t);
        }
        s_menuPause.SetPolicy(menu::Policy::Coop);
        InstallSyncHooks();
    }

    // Review finding 5: a session can end (the 20 s settle timeout, the game closing on the other PC)
    // with the partner puppet parked below the floor, this player's own character parked while it
    // spectated, or the puppet not solid. Without a session nothing runs ReconcilePuppet or
    // UpdateSpectatorOwnUnit again, so the first playable frame after it puts things back here.
    void HandBackAfterSession(::game::chara::sPlayer* players)
    {
        auto ctrl = players->mpControlled;
        auto partner = players->mpPartner;
        if (ctrl == nullptr)
            return;
        // A spectator's own unit, or the parked puppet: whichever is parked, next to the other one.
        ::game::chara::uPlayerBase* parked = s_spectateParked != nullptr ? s_spectateParked : s_parkedByUs ? partner : nullptr;
        if (parked != nullptr && parked != ctrl && parked != partner)
            parked = nullptr; // no longer one of sPlayer's characters (deleted): nothing to show
        if (parked != nullptr)
        {
            ::game::chara::uPlayerBase* other = parked == ctrl ? partner : ctrl;
            if (other != nullptr && SceneOf(other) != nullptr && (s_spectateParked != nullptr || SceneOf(parked) == SceneOf(other)))
            {
                // A spot in one of the scene's camera zones, as UpdateSpectatorOwnUnit (coop/unpark.h).
                auto scene = SceneOf(other);
                float ownPos[3] = {parked->mPos[0], parked->mPos[1], parked->mPos[2]};
                float otherPos[3] = {other->mPos[0], other->mPos[1], other->mPos[2]};
                bool parkKnown = s_spectateParked != nullptr && s_spectateParkKnown;
                auto spot = enhanced::coop::unpark::Choose(ownPos, YawOf(parked), s_spectateParkPos, parkKnown, otherPos, YawOf(other),
                                                          [scene](const float* p) { return InCameraZone(scene, p) != 0; });
                Unpark(parked, scene, spot.pos, spot.yaw, "the session ended");
            }
            else
            {
                // In another loaded room: the vanilla "stayed behind" partner, back where it was hidden.
                parked->mPos[0] = s_parkPos[0];
                parked->mPos[1] = s_parkPos[1] + kParkDepth;
                parked->mPos[2] = s_parkPos[2];
                parked->setModelVisible(kHideParked, true);
                enhanced::Log("coop: the session ended: the parked unit is shown again in its own room");
            }
        }
        s_parkedByUs = false;
        s_spectateParked = nullptr;
        s_spectateParkKnown = false;
        // The puppet is not solid while driven (DrivePuppet); the AI's partner is.
        if (partner != nullptr && (partner->mCollision & 1))
        {
            partner->offCommonFlag(1);
            enhanced::Log("coop: the session ended: the partner is solid again");
        }
        if (partner != nullptr)
            ReleaseHeld(partner, "the session ended");
        s_held.Reset();
    }

    void DebugSetCostume(uint8_t costume)
    {
        s_testCostume = costume;
        enhanced::Log("coop: test: requested controlled outfit %u", costume);
    }

    void OnRoomPlayable()
    {
        if (s_handBackPending && !GetConfig().session)
        {
            s_handBackPending = false;
            Guarded([]
            {
                if (auto players = Players())
                    HandBackAfterSession(players);
            });
        }
        if (!Enabled())
            return;
        bool spectating = StorySpectating();
        Guarded([&]
        {
            s_frame++;
            auto players = Players();
            if (players == nullptr)
                return;
            // Unpark first; the swap back comes on the next frame.
            bool unparked = !spectating && UpdateSpectatorOwnUnit(players, false);
            if (!unparked)
                ApplyCharacter(players);
            if (spectating)
                UpdateSpectatorOwnUnit(players, true);
            UpdateSwapPlace(players);
            CheckThinks(players, nullptr);
            if (Opt().blockZap && players->mTeamMode != 0)
            {
                Log("coop: team mode was follow; set to stay");
                players->mTeamMode = 0;
            }
            if (auto local = players->mpControlled)
            {
                RecordTrail(local);
                // What an enemy grabbing us on the other PC (the room owner) reads as our struggles: the
                // frames our think says we struggle (uEnemyBase::enemyLeverCheck asks the same) while held.
                auto think = local->mpThink;
                if (!spectating && think != nullptr && think->mState == 2 && think->reverCheck())
                    s_localStruggles++;
            }
            s_playableThisFrame = true;
            if (NetPartner() && !spectating)
                ReconcilePuppet(players);
            LogState(players);
        });
        if (GetConfig().session)
        {
            SyncOnPlayable();
            StoryOnPlayable();
        }
    }

    void OnLateFrame()
    {
        s_frameCounter++;
        uint32_t now = NowMs();
        if (s_statSince == 0)
            s_statSince = now;
        if (GetConfig().session)
        {
            net::SteamGameThreadTick(); // transport=steam: registers steam_api.dll callbacks on this thread
            ReceiveMessages();
        }
        UpdateMenuPause();
        UpdateSpectatorFreeze();
        if (s_localLoad.Waiting())
        {
            // A swap's or a test's wear on one of our two units (only while it still is one).
            auto players = ::game::chara::sPlayer::m_instance;
            if (players != nullptr && s_localLoadUnit != nullptr &&
                (players->mpControlled == s_localLoadUnit || players->mpPartner == s_localLoadUnit))
                TickWear(s_localLoad, s_localLoadUnit, s_localLoadWho, s_localLoadAsInventory);
            else
                s_localLoad.Cancel();
        }
        UpdateSwap(); // before the watch: the button's short press toggles it
        UpdateAway();
        UpdateVeil(); // after both: a veil they start shows its sound and filter in this frame
        if (s_soloFrom != 0 && SyncArea() != 3)
            s_soloFrom = 0; // another game comes
        if (GetConfig().session)
        {
            SyncOnLateFrame();
            StoryOnLateFrame();
            WatchDeletedPartner();
            Guarded([&] { UpdateCostumes(); });
            SendState();
            if (now - s_statSince >= 5000)
                LogStats(now);
            FrameTick(now);
            UpdateDebugState();
            if (s_frameCounter - s_lastStatusFrame >= 10)
            {
                s_lastStatusFrame = s_frameCounter;
                UpdateStatus(Opt().overlay);
            }
            // The connection state the next frame works with (a new connection's messages come
            // from the frame after the one whose glue reset for it).
            net::EndFrame();
        }
        s_playableThisFrame = false;
    }

    DebugStateData& DebugState() { return EnhancedDebugState; }

    bool SwapQueueMessage(uint16_t type, const std::vector<uint8_t>& payload)
    {
        if (!swap::IsSwapMessage(type))
            return false;
        // Handled in UpdateSwap, in order with the shared state's inbox.
        if (s_swapInbox.size() < 16)
            s_swapInbox.push_back({type, payload, SyncInboxTicket()});
        return true;
    }

    void SpectateStart(const char* label)
    {
        const char* use = enhanced::coop::spectate::LabelFormatOk(label) ? label : "Spectating %s";
        bool changed = !s_spectateCalled || std::strcmp(use, s_spectateLabel) != 0;
        std::snprintf(s_spectateLabel, sizeof(s_spectateLabel), "%s", use);
        if (changed)
            Log("coop: spectate: started from code (label \"%s\")", s_spectateLabel);
        s_spectateCalled = true;
    }

    void SpectateStop()
    {
        if (s_spectateCalled)
            Log("coop: spectate: stopped from code");
        s_spectateCalled = false;
    }

    bool SpectateStarted() { return s_spectateCalled; }

    bool SpectateActive() { return s_away.Mode() != spectate::AwayMode::Off; }

    void SwapDebugHold(uint32_t ms)
    {
        s_swapVirtualUntil = ms == 0 ? 0 : NowMs() + ms;
        Log("coop: swap: test: the switch-character button %s", ms == 0 ? "let go" : "held (CoopTest 30)");
    }

    bool RemoteMotionOk(const ::game::chara::uCharaBase* unit, uint16_t packed, const char* who)
    {
        bool ok = false;
        uint32_t count = 0;
        if (unit != nullptr && game::MotionShapeOk(packed))
            Guarded([&] {
                auto list = unit->mpMotionBanks[game::MotionBank(packed)];
                auto header = list != nullptr ? list->mpHeader : nullptr;
                count = header != nullptr ? header->mCount : 0;
                ok = game::MotionInBank(packed, count);
            });
        if (!ok)
        {
            static uint32_t s_logged;
            if (s_logged++ < 20)
                Log("coop: %s: remote motion 0x%04X not played: this unit has no such motion (bank %u count %u)", who, packed,
                    game::MotionBank(packed), count);
        }
        return ok;
    }

    bool RemoteWeaponOk(uint32_t weapon, const char* who)
    {
        if (game::ValidWeapon(weapon))
            return true;
        static uint32_t s_logged;
        if (s_logged++ < 20)
            Log("coop: %s: remote weapon %u not set: weapon ids are 0..%u", who, weapon, game::kMaxWeaponId);
        return false;
    }

    void RevertSessionPatches()
    {
        ApplySessionPatches(false);
        s_menuPause.SetPolicy(menu::Policy::Coop);
        // Parked or driven units are put back on the next playable frame (HandBackAfterSession).
        s_handBackPending = s_parkedByUs || s_spectateParked != nullptr || s_driven;
        if (s_handBackPending)
            Log("coop: the session ended with %s: handed back on the next playable frame",
                s_spectateParked != nullptr ? "this player's own character parked (spectating)"
                : s_parkedByUs              ? "the partner parked"
                                            : "the partner driven");
        s_driven = false;
        s_push.Reset();
        s_pushPresent = false;
        s_remote.Reset();
        EnhancedDebugState.status[0] = '\0';
    }

    bool CoopSoloSettled()
    {
        bool settled = false;
        Guarded([&] {
            auto players = Players();
            settled = players != nullptr && !s_driven && !s_parkedByUs && s_spectateParked == nullptr && !StorySpectating() &&
                      !SyncSelfReloadBusy();
            if (!settled || players == nullptr)
                return;
            // The swap back after a spectate comes a frame after the unpark: our own character in control, unless it
            // isn't in this game at all (Billy before he joins the story: this player goes on with Rebecca), or the
            // story has the other one in play (alone in a split where ours waits: split 3's brake; open items day,
            // 16 Dec 2026: the hand-back waited out its 20 s there).
            auto ctrl = players->mpControlled;
            auto partner = players->mpPartner;
            int own = Opt().character == PlayerCharacter::Billy ? 2 : Opt().character == PlayerCharacter::Rebecca ? 1 : 0;
            int solo = SoloMode();
            bool ownInGame = (ctrl != nullptr && CharacterOf(ctrl) == own) || (partner != nullptr && CharacterOf(partner) == own);
            settled = ctrl != nullptr && (own == 0 || CharacterOf(ctrl) == own || (solo > 0 && CharacterOf(ctrl) == solo) || !ownInGame);
        });
        return settled;
    }

    void DebugSwapCharacter()
    {
        Guarded([] {
            auto players = Players();
            auto ctrl = players != nullptr ? players->mpControlled : nullptr;
            auto partner = players != nullptr ? players->mpPartner : nullptr;
            const char* why = nullptr;
            if (ctrl == nullptr || partner == nullptr)
                why = "no partner";
            else if (GetConfig().session && RuntimeSessionState() != 0)
                why = "a co-op session is live";
            else if (SceneOf(ctrl) != SceneOf(partner))
                why = "the other character is in another room";
            if (why != nullptr)
            {
                Log("coop: debug zap refused: %s", why);
                return;
            }
            int to = CharacterOf(ctrl) == 2 ? 1 : 2;
            s_soloFrom = 0; // the player's own choice from here
            players->playerChange(to);
            players->resetAfterChg();
            Log("coop: debug zap: control goes to %s", to == 2 ? "Billy" : "Rebecca");
        });
    }

    int OwnCharacterForSession()
    {
        int c = ControlledCharacterNow();
        if (c != 0 && s_soloFrom != 0 && s_soloFrom != c)
        {
            enhanced::Log("coop: this game plays %s since it was alone in a split; its own character was %s: it keeps that one",
                         c == 2 ? "Billy" : "Rebecca", s_soloFrom == 2 ? "Billy" : "Rebecca");
            return s_soloFrom;
        }
        return c;
    }

    int ControlledCharacterNow()
    {
        int c = 0;
        if (SyncArea() != 3)
        {
            s_soloFrom = 0;
            return 0;
        }
        Guarded([&] {
            auto players = Players();
            auto ctrl = players != nullptr ? players->mpControlled : nullptr;
            c = ctrl != nullptr ? CharacterOf(ctrl) : 0;
        });
        return c == 1 || c == 2 ? c : 0;
    }

    void MenuDebugPolicy(int policy)
    {
        auto p = policy == 1 ? menu::Policy::Always : policy == 2 ? menu::Policy::Never : menu::Policy::Coop;
        s_menuPause.SetPolicy(p);
        Log("coop: menu: pause policy set to %s (bot)", p == menu::Policy::Always ? "always"
                                                        : p == menu::Policy::Never ? "never"
                                                                                   : "the co-op rule");
    }

    void PuppetWeaponReset()
    {
        s_appliedWeapon = 0xFFFFFFFF;
    }

    void WearLocalLoaded(::game::chara::uPlayerBase* unit, uint32_t weapon, const char* who, bool asInventory)
    {
        s_localLoadUnit = unit;
        s_localLoadWho = who;
        s_localLoadAsInventory = asInventory;
        WearLoaded(s_localLoad, unit, weapon, who, asInventory);
    }

    bool PuppetDriven()
    {
        return NetPartner() && s_driven && NetDriven();
    }

    bool PlayerUnitParked(const ::game::chara::uCharaBase* unit)
    {
        if (unit == nullptr)
            return false;
        if (unit == s_spectateParked)
            return true;
        auto players = Players();
        return s_parkedByUs && players != nullptr && players->mpPartner == unit;
    }

    bool SpectatorParkForCapture(bool atPlace)
    {
        bool done = false;
        Guarded([&]
        {
            auto players = Players();
            auto unit = s_spectateParked;
            if (unit == nullptr || players == nullptr || (players->mpPartner != unit && players->mpControlled != unit))
                return;
            unit->mPos[0] = s_parkPos[0];
            unit->mPos[1] = s_parkPos[1] + (atPlace ? kParkDepth : 0.0f);
            unit->mPos[2] = s_parkPos[2];
            done = true;
        });
        return done;
    }

    int RemotePlayerRoom()
    {
        return NetAlive() ? s_remote.Latest().room : -1;
    }

    int RemotePlayerListRoom()
    {
        return NetAlive() ? s_remote.Latest().listRoom : -1;
    }

    bool RemotePlayerSpectating()
    {
        return NetAlive() && (s_remote.Latest().flags & game::kStateSpectating) != 0;
    }

    bool RemotePlayerAway()
    {
        return NetAlive() && (s_remote.Latest().flags & game::kStateAway) != 0;
    }

    bool RemotePlayerThink(uint8_t& state, uint8_t& sub)
    {
        state = sub = 0;
        if (!NetAlive() || s_remote.Count() == 0)
            return false;
        state = s_remote.Latest().thinkState;
        sub = s_remote.Latest().thinkSub;
        return true;
    }
    bool RemotePlayerMotion(uint16_t& motion)
    {
        motion = 0xFFFF;
        if (!NetAlive() || s_remote.Count() == 0)
            return false;
        motion = s_remote.Latest().motion0;
        return true;
    }

    bool PuppetStruggles()
    {
        return NetAlive() && s_struggleRelay.Take(NowMs());
    }

    float PuppetStruggleWeight(float padWeight, bool cerberusPin)
    {
        if (!NetAlive())
            return 1.0f;
        const auto& st = s_remote.Latest();
        return enhanced::coop::struggle::PuppetWeight((st.flags & game::kStatePadInput) != 0, padWeight, cerberusPin, st.condition);
    }

    uint32_t PuppetStrugglesReceived() { return s_struggleRelay.Received(); }

    bool RemoteThinkState(int& state, int& sub)
    {
        if (!NetAlive() || s_remote.Count() == 0)
            return false;
        const auto& st = s_remote.Latest();
        if (st.flags & game::kStateSpectating)
            return false;
        state = st.thinkState;
        sub = st.thinkSub;
        return true;
    }

    bool RemoteDoor(RemoteDoorInfo& out)
    {
        if (!NetAlive() || s_remote.Count() == 0)
            return false;
        const auto& st = s_remote.Latest();
        if (!(st.flags & game::kStateDoor) || st.doorRoom < 0)
            return false;
        out.room = st.doorRoom;
        out.entry = st.doorEntry;
        out.model = st.doorModel;
        out.direction = st.doorDir;
        out.fromRoom = st.listRoom;
        return true;
    }

    bool RemotePlayerLastPlace(RemotePlace& out)
    {
        if (!s_apartKnown || !s_parkedByUs || s_remote.Count() != 0 || enhanced::coop::StorySpectating())
            return false;
        out = s_apart;
        return true;
    }

    bool RemotePlayerElsewhere(RemotePlace& out)
    {
        if (!NetAlive() || !s_parkedByUs || enhanced::coop::StorySpectating() || RemotePlayerSpectating())
            return false;
        auto players = Players();
        auto local = players != nullptr ? players->mpControlled : nullptr;
        const auto& st = s_remote.Latest();
        if (local == nullptr || st.room < 0 || st.listRoom < 0 || st.room == RoomOf(local))
            return false;
        out.room = st.room;
        out.listRoom = st.listRoom;
        for (int i = 0; i < 3; i++)
            out.pos[i] = st.pos[i] - st.origin[i];
        out.yaw = st.yaw;
        return true;
    }

    void OnRoomTransition(int room, int entry, unsigned flags)
    {
        if (GetConfig().session)
            EnemyOnLocalLeave();
        if (!NetPartner())
            return;
        Guarded([&]
        {
            auto players = Players();
            auto partner = players != nullptr ? players->mpPartner : nullptr;
            char code[16];
            FormatRoomCode(room, code);
            Log("coop: door to %s entry %d flags 0x%X; partner %s", code, entry, flags,
                partner == nullptr ? "none" : SceneOf(partner) == nullptr ? "parked" : "in a scene");
            // Nothing to do here: with (flags & 3) == 1 the partner stays in its room (that room
            // stays loaded, as in vanilla when the partner stays behind); with 2 it comes along,
            // and the next playable frame hides it again if the remote player is elsewhere.
        });
    }

    void OnRoomTransitionDone()
    {
        s_localArrivedMs = NowMs();
        if (!NetPartner())
            return;
        Guarded([&]
        {
            auto players = Players();
            auto partner = players != nullptr ? players->mpPartner : nullptr;
            auto local = players != nullptr ? players->mpControlled : nullptr;
            if (partner == nullptr || local == nullptr)
                return;
            char a[16], b[16];
            FormatRoomCode(RoomOf(local), a);
            FormatRoomCode(RoomOf(partner), b);
            // Bringing the puppet into the local room from a room it stayed behind in leaves that
            // room loaded with nobody in it (vanilla never does that: the transition only tears
            // down the room it leaves, and only when the partner is not in it). Tear such rooms
            // down here, right after the transition, the way the transition does (0x61E4E5).
            auto sceneInfo = ::game::scene::sSceneInfo::m_instance;
            // With shared state, a room the remote player owns must not stay loaded here (its live
            // units would never be stored, and the owner's hand-off couldn't be applied). If the
            // remote player isn't in the new room, the puppet moves into it hidden, so the room it
            // stayed behind in is torn down like any other.
            game::PlayerState t;
            if (sceneInfo != nullptr && NetDriven() && SceneOf(partner) != SceneOf(local) &&
                s_remote.Sample(NowMs(), static_cast<uint32_t>(Opt().interpDelayMs), t) && t.room != RoomOf(local))
            {
                if (!s_parkedByUs)
                    Park(partner, "the local player went through a door");
                sceneInfo->entryChara(SceneOf(local), partner);
                s_parkPos[0] = local->mPos[0];
                s_parkPos[1] = local->mPos[1] - kParkDepth;
                s_parkPos[2] = local->mPos[2];
                partner->mPos[0] = s_parkPos[0];
                partner->mPos[1] = s_parkPos[1];
                partner->mPos[2] = s_parkPos[2];
                Log("coop: hidden puppet moved into %s with the local player", a);
            }
            if (sceneInfo != nullptr)
                for (int i = 0; i < 4; i++)
                {
                    auto scene = sceneInfo->mpScenes[i];
                    if (scene == nullptr || (scene->mFlags & 1) == 0 || scene == sceneInfo->mpCurrent ||
                        scene == SceneOf(local) || scene == SceneOf(partner))
                        continue;
                    char code[16];
                    FormatRoomCode(scene->mRoom, code);
                    Log("coop: tearing down %s (slot %d): no player is in it", code, i);
                    sceneInfo->sceneDelete(scene);
                }
            // The four scene slots (sSceneInfo +0x2DC70), to see which rooms stay loaded.
            char slots[4][16] = {"-", "-", "-", "-"};
            if (sceneInfo != nullptr)
                for (int i = 0; i < 4; i++)
                    if (auto scene = sceneInfo->mpScenes[i])
                        FormatRoomCode(scene->mRoom, slots[i]);
            Log("coop: after the door: local in %s, partner in %s%s; scenes %s %s %s %s", a, b,
                s_parkedByUs ? " (hidden)" : "", slots[0], slots[1], slots[2], slots[3]);
        });
    }

}
