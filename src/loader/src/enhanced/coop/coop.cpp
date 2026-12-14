// Co-op in game (issue #139): a session from the command line (--host / --join) or a Steam invite,
// and the test switches of enhanced-debug.ini's [coop] section (config.h lists them, as does the Co-op
// wiki page). Nothing here runs without a session (or an in-game test key).
//
// With role= (a session), the partner is the other player's character: a network puppet driven by
// the PlayerState messages of game_format.h.
//   * Each PC sends its own character ~30 times a second (OnLateFrame -> SendState).
//   * The partner's AI think (cPlayerSubThink vtable +0x14) is replaced (Hook_SubThink). While a
//     remote state is there, the hook places the partner at the remote position (interpolated
//     interp_delay ms behind), plays the remote motion and weapon, and keeps its HP at the remote
//     HP. Without a connection (or after a disconnect) the hook runs the AI again.
//   * When the remote player is in another room, the puppet is parked: out of every scene
//     (vtable +0xD4(NULL)) and hidden (hide reason 8), so nothing updates, draws or targets it.
//     When the rooms match again it is added to the current scene (sSceneInfo::addChara) at the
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
// inventory_pause=0|1 (M16: the inventory and map pause rule, menu_pause.h), background=1, character_on_load=0.
//
// Game addresses (Jan 28 2025 build), see the Co-op and Executable wiki pages.

#include "../coop/coop.h"
#include "../coop/debug_state.h"
#include "../coop/game_format.h"
#include "../coop/player_push.h"
#include "../coop/puppet_held.h"
#include "../coop/steam_link.h"
#include "../coop/transport.h"
#include "../coop/unpark.h"
#include "../debugdraw.h"
#include "../guard.h"
#include "../hook.h"
#include "../loader.h"
#include "../log.h"

#include <psapi.h>

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

// Exported by name (dinput8.def) for tools/re0-inspect: see debug_state.h. Both compilers: the
// MinGW build is the one that ships.
extern "C"
{
    enhanced::coop::DebugStateData BiorandDebugState = {{'B', 'R', 'D', 'B', 'G', '0', '1', '\0'}, enhanced::coop::kDebugStateVersion};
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
    constexpr uintptr_t kPlayerManager = 0xDCBF3C;   // sPlayer*
    constexpr size_t kPlayerControlled = 0x2C;       // uPlayer* (slot 0)
    constexpr size_t kPlayerPartner = 0x3C;          // uPlayer* (slot 1)
    constexpr size_t kPlayerTeamMode = 0x40;         // u8: 1 = follow
    constexpr uintptr_t kSwapPlayer = 0x4ECC30;      // __thiscall(sPlayer*, int mode), ret 4
    constexpr uintptr_t kSwapPlayerCallSites[] = {0x569869, 0x58242B, 0x5824E8, 0x582964, 0x5829E6, 0x58404B,
                                                  0x5840CD, 0x5E6162, 0x607304, 0x60F115, 0x60FC71};
    constexpr uintptr_t kPlayerRefresh = 0x4ECCF0;   // __thiscall(sPlayer*): both units' vtable +0x104
    constexpr uintptr_t kSetTeamMode = 0x4ECDF0;     // __thiscall(sPlayer*, u8 follow), ret 4
    constexpr uintptr_t kSetTeamModeCallSites[] = {0x512BFB, 0x569EAB, 0x569F2B, 0x5737DA, 0x59D084,
                                                   0x5E1BB3, 0x5E9255, 0x60FCCB, 0x61E43B};

    // sRoomControl::requestPhase(9) = Change (zap). 0x50395E: player think (the change key);
    // 0x4FED48: player think; 0x57FCA8: a script op. CharChange (0x5696F7) and the CharChange2 room
    // change path (0x56977C) also request it.
    constexpr uintptr_t kRequestPhase = 0x610E00;    // __thiscall(sRoomControl*, int phase), ret 4
    constexpr uintptr_t kRequestChangeCallSites[] = {0x50395E, 0x4FED48, 0x57FCA8, 0x5696F7, 0x56977C};
    constexpr int kPhaseChange = 9;

    // Partner AI: cPlayerSubThink vtable 0xCC99B8, slot +0x14 = think (0x4F7E30), called from the
    // uPlayer update (0x513190) as think->vtbl[+0x14](unit).
    constexpr uintptr_t kSubThinkSlot = 0xCC99B8 + 0x14;
    constexpr uintptr_t kSubThink = 0x4F7E30;        // __thiscall(cPlayerSubThink*, uPlayer*), ret 4

    // Camera: CharChange2 calls this after a swap within one scene (0x569B36).
    constexpr uintptr_t kCameraSystem = 0xDCE9DC;
    constexpr uintptr_t kCameraFollow = 0x53F7A0;    // __thiscall(cam*, cScene*, float* pos), ret 8
    constexpr uintptr_t kUnitGetScene = 0x526490;    // __thiscall(uCharaBase*) -> cScene*

    // Menu pause (M16, menu_pause.h): the inventory's enter (cRoomPhaseSubScreen 0x60BF20) and the
    // map's (cRoomPhaseMap 0x60A530) turn sGameUnit pause modes 7 and 8 on; cRoomPhaseMain's update
    // already did before it requested the phase. Their leave turns them off (0x60C5B4/0x60C5C3, the
    // map's update 0x60A6E9/0x60A6F8) and stays as it is. Each late frame in such a menu sets the two
    // modes to the co-op rule's answer.
    constexpr uintptr_t kSetPauseMode = 0x652CE0;    // __thiscall(sGameUnit*, int mode, int on), ret 8
    constexpr uintptr_t kGameUnit = 0xE2D434;        // sGameUnit*
    constexpr size_t kGameUnitPauseModes = 0x33D8D0; // u32 mask of enabled pause modes
    constexpr int kMenuPauseModes[] = {7, 8};
    // sRoomControl's phase manager: current phase +0xCC, the stack of phases under it +0xD4 (u32 x 8),
    // its depth +0xF4 (requestPhase 0x610E00 -> 0x60A340 pushes, 0x610DF0 -> 0x60A330 pops).
    constexpr uintptr_t kRoomControl = 0xDCBEB4;
    constexpr size_t kRoomPhase = 0xCC, kRoomPhaseStack = 0xD4, kRoomPhaseDepth = 0xF4;
    constexpr size_t kUnitThinkPtr = 0x67B8;         // cPlayerThinkBase*: +0x08 state, +0x0C sub
    // sSubMenu*: +0x2C mode (update 0x5D8040): 6 the inventory, 7 after a command (fade), 8 its map, 9 its
    // second command's screen, 0xB/0xC exit, 13 closed (0x5D7E70 tests 13).
    constexpr uintptr_t kSubMenu = 0xDCEBD0;
    constexpr size_t kSubMenuMode = 0x2C;

    // Units
    constexpr size_t kUnitPos = 0x40;                // float[3]
    constexpr size_t kUnitQuat = 0x50;               // float[4] x, y, z, w
    constexpr size_t kUnitScene = 0xFF4;             // cScene*
    constexpr size_t kUnitHealth = 0x1030;           // i32
    constexpr size_t kUnitMotion = 0x4A4;            // u16: (bank << 8) | motion, vtable +0x10C reads it
    constexpr size_t kUnitMotionFrame = 0x4EC;       // float: layer 0 current frame
    constexpr uintptr_t kUnitSetMotionLayer0 = 0x521AC0; // __thiscall(unit, packed, flag, float interp, float start), ret 0x10
    constexpr uintptr_t kUnitSetYaw = 0x71AC90;      // __thiscall(cUnit*, float rad), ret 4
    constexpr uintptr_t kBillyVtMain = 0xCCF5A0;
    constexpr uintptr_t kBillyVtDemo = 0xCCFA50;
    constexpr uintptr_t kRebeccaVtMain = 0xCCFD10;
    constexpr uintptr_t kRebeccaVtDemo = 0xCCF900;
    constexpr size_t kSceneRoom = 0x0C;

    // Game state flags (sGameState +0x50, the getter 0xA885B0). Bit 14 freezes charas outside the
    // current scene (0x526B30).
    constexpr uintptr_t kGameState = 0xDCBE9C;
    constexpr size_t kGameStateFlags = 0x50;

    using enhanced::coop::PlayerCharacter;
    using enhanced::coop::PartnerMode;
    using enhanced::coop::PuppetSource;

    const enhanced::coop::GameOptions& Opt()
    {
        return enhanced::coop::GetConfig().game;
    }

    using SwapPlayerFn = void(__thiscall*)(void* players, int mode);
    using VoidThisFn = void(__thiscall*)(void* self);
    using SetTeamModeFn = void(__thiscall*)(void* players, uint8_t follow);
    using RequestPhaseFn = void(__thiscall*)(void* roomControl, int phase);
    using SubThinkFn = void(__thiscall*)(void* think, void* unit);
    using CameraFollowFn = void(__thiscall*)(void* camera, void* scene, float* pos);
    using GetSceneFn = void*(__thiscall*)(void* unit);
    using SetPauseModeFn = void(__thiscall*)(void* gameUnit, int mode, int on);
    using SetYawFn = void(__thiscall*)(void* unit, float rad);
    using SetMotionFn = void(__thiscall*)(void* unit, uint32_t packed, uint32_t flag, float interp, float start);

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

    uint8_t* Players()
    {
        return *reinterpret_cast<uint8_t**>(kPlayerManager);
    }

    // 1 Rebecca, 2 Billy, 0 unknown (swapPlayer's mode numbers).
    int CharacterOf(const void* unit)
    {
        if (unit == nullptr)
            return 0;
        auto vt = *static_cast<const uintptr_t*>(unit);
        if (vt == kBillyVtMain || vt == kBillyVtDemo)
            return 2;
        if (vt == kRebeccaVtMain || vt == kRebeccaVtDemo)
            return 1;
        return 0;
    }

    float YawOf(const void* unit)
    {
        return 2.0f * std::atan2(ReadAt<float>(unit, kUnitQuat + 4), ReadAt<float>(unit, kUnitQuat + 12));
    }

    int RoomOf(const void* unit)
    {
        auto scene = ReadAt<const uint8_t*>(unit, kUnitScene);
        return scene != nullptr ? ReadAt<int>(scene, kSceneRoom) : -1;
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

    int DesiredMode()
    {
        // M6: while this player spectates, the controlled unit is the other player's character (a
        // new game has no Billy until tr0f T4, so it already is; after a mid-game split such as the
        // ch03 cable car both units exist, and ApplyCharacter swaps to it).
        if (enhanced::coop::StorySpectating())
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

    void __fastcall Hook_SwapPlayer(void* players, void* /*edx*/, int mode)
    {
        uintptr_t from = COOP_RETURN_ADDRESS() - 5;
        int desired = DesiredMode();
        if (mode == 0 && Opt().blockZap)
        {
            enhanced::Log("coop: blocked swapPlayer(0) (zap) from 0x%08X", static_cast<unsigned>(from));
            return;
        }
        if ((mode == 1 || mode == 2) && desired > 0 && mode != desired && Opt().characterOnLoad)
        {
            enhanced::Log("coop: swapPlayer(%d) from 0x%08X -> swapPlayer(%d) (character=%s)", mode,
                         static_cast<unsigned>(from), desired, desired == 2 ? "billy" : "rebecca");
            mode = desired;
        }
        reinterpret_cast<SwapPlayerFn>(kSwapPlayer)(players, mode);
    }

    void __fastcall Hook_SetTeamMode(void* players, void* /*edx*/, uint8_t follow)
    {
        if (Opt().blockZap && follow != 0)
        {
            enhanced::Log("coop: blocked setTeamMode(follow) from 0x%08X",
                         static_cast<unsigned>(COOP_RETURN_ADDRESS() - 5));
            follow = 0;
        }
        reinterpret_cast<SetTeamModeFn>(kSetTeamMode)(players, follow);
    }

    void __fastcall Hook_RequestChange(void* roomControl, void* /*edx*/, int phase)
    {
        if (phase == kPhaseChange && Opt().blockZap)
        {
            enhanced::Log("coop: blocked room phase 9 (Change) from 0x%08X",
                         static_cast<unsigned>(COOP_RETURN_ADDRESS() - 5));
            return;
        }
        reinterpret_cast<RequestPhaseFn>(kRequestPhase)(roomControl, phase);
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

    void RecordTrail(const uint8_t* local)
    {
        Sample& s = s_trail[s_trailHead];
        s.x = ReadAt<float>(local, kUnitPos + 0);
        s.y = ReadAt<float>(local, kUnitPos + 4);
        s.z = ReadAt<float>(local, kUnitPos + 8);
        s.yaw = YawOf(local);
        s.room = RoomOf(local);
        s.motion = ReadAt<uint16_t>(local, kUnitMotion);
        s.frame = ReadAt<float>(local, kUnitMotionFrame);
        s_trailHead = (s_trailHead + 1) % kTrailSize;
        if (s_trailCount < kTrailSize)
            s_trailCount++;
    }

    bool PuppetTarget(const uint8_t* local, Sample& out)
    {
        switch (Opt().source)
        {
        case PuppetSource::Offset:
        {
            float yaw = YawOf(local);
            // Facing is (sin yaw, cos yaw); "right" is (cos yaw, -sin yaw).
            float c = std::cos(yaw), s = std::sin(yaw);
            out.x = ReadAt<float>(local, kUnitPos + 0) + Opt().offsetX * c + Opt().offsetZ * s;
            out.y = ReadAt<float>(local, kUnitPos + 4);
            out.z = ReadAt<float>(local, kUnitPos + 8) - Opt().offsetX * s + Opt().offsetZ * c;
            out.yaw = yaw;
            out.room = RoomOf(local);
            out.motion = ReadAt<uint16_t>(local, kUnitMotion);
            out.frame = ReadAt<float>(local, kUnitMotionFrame);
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

    SubThinkFn s_realSubThink;

    // --- Network puppet ---------------------------------------------------------------------------

    namespace game = enhanced::coop::game;
    namespace net = enhanced::coop::net;

    // More unit fields (see the Co-op wiki page, "Player unit layout").
    constexpr size_t kUnitFlags = 0x0C;              // u32: 0x4000 drawn
    constexpr size_t kUnitMotion1 = 0x5E4;           // u16: layer 1 packed motion
    constexpr size_t kUnitMotionFrame1 = 0x62C;      // float: layer 1 frame
    constexpr size_t kUnitMotionLast = 0x4F4;        // float: layer 0 frame count - 1
    constexpr size_t kUnitMotionSpeed = 0x4FC;       // float: layer 0 speed
    constexpr size_t kUnitThink = 0x67B8;            // cPlayerThinkBase*: +0x08 state, +0x0C sub state
    constexpr size_t kUnitCondition = 0x68BC;        // u32
    constexpr size_t kUnitStatus = 0x68C4;           // u32 (lock +0x67A0): 0x1 poison, 0x100 a hit only takes life (puppet_held.h)
    constexpr size_t kUnitWeapon = 0x6950;           // u32: equipped weapon item id
    constexpr size_t kUnitAimDir = 0x6954;           // u32
    constexpr size_t kSceneCameraCut = 0x10;
    constexpr uintptr_t kSceneInfo = 0xDCBF40;       // sSceneInfo*
    constexpr size_t kSceneSlots = 0x2DC70;          // cScene*[4]
    constexpr size_t kSceneInfoCurrent = 0x20;       // cScene*: the current scene
    constexpr uintptr_t kTeardownScene = 0x61DDE0;   // __thiscall(sSceneInfo*, cScene*), ret 4
    constexpr uintptr_t kAddChara = 0x619E30;        // __thiscall(sSceneInfo*, cScene*, unit), ret 8
    constexpr uintptr_t kSetHideReason = 0x6534F0;   // __thiscall(uGameModel*, u32 bit, bool visible), ret 8
    constexpr uintptr_t kSetMotionLayer = 0x521B00;  // __thiscall(unit, layer, packed, flags, float interp, float start), ret 0x14
    constexpr uintptr_t kSetWeapon = 0x50D870;       // __thiscall(unit, u32 item), ret 4
    constexpr uint32_t kHideSceneChange = 2;         // setCurrentScene's hide reason
    constexpr uint32_t kHideParked = 8;              // ours: the remote player is in another room
    constexpr uint32_t kRemoteStaleMs = 5000;        // no state for this long: the AI takes over

    using AddCharaFn = void(__thiscall*)(void* sceneInfo, void* scene, void* unit);
    using TeardownSceneFn = void(__thiscall*)(void* sceneInfo, void* scene);
    using SetHideReasonFn = void(__thiscall*)(void* unit, uint32_t bit, bool visible);
    using SetMotionLayerFn = void(__thiscall*)(void* unit, uint32_t layer, uint32_t packed, uint32_t flags, float interp,
                                               float start);
    using SetWeaponFn = void(__thiscall*)(void* unit, uint32_t item);

    LARGE_INTEGER s_qpcFreq;

    uint32_t NowMs()
    {
        if (s_qpcFreq.QuadPart == 0)
            QueryPerformanceFrequency(&s_qpcFreq);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return static_cast<uint32_t>(now.QuadPart * 1000 / s_qpcFreq.QuadPart);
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
    uint32_t s_sent, s_received, s_rejected, s_parks, s_unparks, s_motionSets, s_resyncs;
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
    uint8_t* s_spectateParked; // this player's own character, hidden while it spectates (a mid-game split)
    float s_spectateParkPos[3]; // where the last spectating frame put it (a script op may move it after)
    bool s_spectateParkKnown;
    bool s_handBackPending;    // the session ended with a unit parked or driven: hand it back on the next playable frame
    int32_t s_puppetHpWritten = -1;    // the HP DrivePuppet wrote last
    uint32_t s_puppetGrabPhase;        // the puppet's grab phase (+0x69CC) last frame
    using BitsFn = void(__thiscall*)(void* unit, uint32_t bits);
    constexpr size_t kUnitCollisionBits = 0x16EC;    // u32: 0x1 not solid (corpses; ours: the puppet, see player_push.h)
    constexpr uint32_t kCollisionHeld = 0x300;       // +0x16EC 0x100 / 0x200: the player's damage and grab states
    constexpr uintptr_t kSetSolidOff = 0x528EE0;     // __thiscall(unit, bits): +0x16EC |= bits
    constexpr uintptr_t kSetSolidOn = 0x528EC0;      // __thiscall(unit, bits): +0x16EC &= ~bits
    constexpr size_t kUnitGrabPhase = 0x69CC;        // u32: written by 0x517340
    constexpr size_t kUnitAttacker = 0x68FC;         // uUnit*: the enemy attacking this player
    constexpr uintptr_t kClearStatus = 0x512050;     // __thiscall(unit, bits), ret 4: +0x68C4 &= ~bits (locked)
    enhanced::coop::held::Mirror s_held;              // the puppet's damage bits and grab phase (puppet_held.h)

    // What the game's release 0x516440 resets besides the +0x16EC bits and the think state: the status
    // 0x1C0, the grab phase and the attacker. Returns the status bits and phase it found.
    void ReleaseDamageState(uint8_t* unit, uint32_t& status, uint32_t& phase)
    {
        status = ReadAt<uint32_t>(unit, kUnitStatus) & enhanced::coop::held::kHeldStatus;
        phase = ReadAt<uint32_t>(unit, kUnitGrabPhase);
        if (status != 0)
            reinterpret_cast<BitsFn>(kClearStatus)(unit, enhanced::coop::held::kHeldStatus);
        if (phase != 0)
            WriteAt<uint32_t>(unit, kUnitGrabPhase, 0);
        WriteAt<void*>(unit, kUnitAttacker, nullptr);
    }

    // A unit the network no longer drives (the AI takes it, the session ended): the damage bits, status
    // and grab phase the held mirror (or a hit while driven) left, unless its own think is in a damage
    // or death state, which clears them itself.
    void ReleaseHeld(uint8_t* unit, const char* why)
    {
        auto think = ReadAt<const uint8_t*>(unit, kUnitThink);
        int32_t state = think != nullptr ? ReadAt<int32_t>(think, 0x08) : 0;
        if (state == 2 || state == 3)
            return;
        uint32_t bits = ReadAt<uint32_t>(unit, kUnitCollisionBits) & kCollisionHeld;
        if (bits != 0)
            reinterpret_cast<BitsFn>(kSetSolidOn)(unit, kCollisionHeld);
        uint32_t status = 0, phase = 0;
        ReleaseDamageState(unit, status, phase);
        if (bits != 0 || status != 0 || phase != 0)
            enhanced::Log("coop: %s: the partner's damage bits 0x%X, status 0x%X and grab phase %u cleared", why, bits, status, phase);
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
        auto partner = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerPartner) : nullptr;
        int own = Opt().character == PlayerCharacter::Billy ? 2 : Opt().character == PlayerCharacter::Rebecca ? 1 : 0;
        return partner == nullptr || own == 0 || CharacterOf(partner) != own;
    }

    void* SceneOf(const void* unit)
    {
        return ReadAt<void*>(unit, kUnitScene);
    }

    // A damage or dying think state (2 / 3) on a unit that is no longer the AI's to run back to state 0.
    // Its damage states (pl_damage.inl, run by the player update 0x513570) go on without the enemy or
    // with the network's motions: the grab state 6 (0x4FD160) with grab phase 1 (0x50DFC0) looks the
    // unit's current motion (+0x4A4) up in its character's grab motion table (0x4F9700: 0xCCB788
    // Rebecca, 0xCCB7E0 Billy) and reads +8 of the result, NULL for any other motion (0x4FD370).
    void ResetDamageThink(uint8_t* unit, const char* why)
    {
        if (auto think = ReadAt<uint8_t*>(unit, kUnitThink))
        {
            int32_t state = ReadAt<int32_t>(think, 0x08);
            if (state == 2 || state == 3)
            {
                int32_t sub = ReadAt<int32_t>(think, 0x0C);
                using ChangeStateFn = void(__thiscall*)(void* think, int state, int sub, int step);
                reinterpret_cast<ChangeStateFn>(0x4FB2A0)(think, 0, 0, 0);
                enhanced::Log("coop: puppet think state %d/%d reset to 0 %s", state, sub, why);
            }
        }
    }

    // Hides the puppet while the remote player is in another room. It keeps its scene: a NULL
    // scene crashes the enemies, which compare getScene(player)->room for both players without a
    // NULL check (e.g. the zombie update at 0x421BFE). In the current room it is also moved far
    // below the floor every frame (DrivePuppet), so no enemy finds it near; in a room this PC no
    // longer shows (the partner stayed behind at a door, as in vanilla) it just stays there.
    void Park(uint8_t* unit, const char* why)
    {
        if (s_parkedByUs)
            return;
        char room[16];
        enhanced::FormatRoomCode(RoomOf(unit), room);
        reinterpret_cast<SetHideReasonFn>(kSetHideReason)(unit, kHideParked, false);
        // A parked puppet in a damage or dying think state would run pl_damage.inl against an
        // enemy that has let go (null read at 0x4FD370): back to state 0.
        ResetDamageThink(unit, "for parking");
        s_parkPos[0] = ReadAt<float>(unit, kUnitPos + 0);
        s_parkPos[1] = ReadAt<float>(unit, kUnitPos + 4) - kParkDepth;
        s_parkPos[2] = ReadAt<float>(unit, kUnitPos + 8);
        s_parkedByUs = true;
        s_parks++;
        enhanced::Log("coop: puppet parked in %s (hidden, flags 0x%08X): %s", room, ReadAt<uint32_t>(unit, kUnitFlags), why);
    }

    // Puts the puppet into the local player's scene at pos / yaw and shows it.
    void Unpark(uint8_t* unit, void* scene, const float* pos, float yaw, const char* why)
    {
        auto sceneInfo = *reinterpret_cast<void**>(kSceneInfo);
        if (sceneInfo == nullptr || scene == nullptr)
            return;
        auto oldScene = static_cast<uint8_t*>(SceneOf(unit));
        if (oldScene != scene)
        {
            reinterpret_cast<AddCharaFn>(kAddChara)(sceneInfo, scene, unit);
            // The room the puppet stayed behind in is now empty here (e.g. after a warp into the
            // room the remote player is already in): tear it down like the transition does, or it
            // stays loaded, its units are never stored and the room hash keeps differing.
            auto si = static_cast<uint8_t*>(sceneInfo);
            if (oldScene != nullptr && (ReadAt<uint32_t>(oldScene, 4) & 1) != 0 && oldScene != ReadAt<uint8_t*>(si, kSceneInfoCurrent))
            {
                char old[16];
                enhanced::FormatRoomCode(ReadAt<int32_t>(oldScene, kSceneRoom), old);
                enhanced::Log("coop: tearing down %s: the puppet left it and no player is in it", old);
                reinterpret_cast<TeardownSceneFn>(kTeardownScene)(sceneInfo, oldScene);
            }
        }
        WriteAt<float>(unit, kUnitPos + 0, pos[0]);
        WriteAt<float>(unit, kUnitPos + 4, pos[1]);
        WriteAt<float>(unit, kUnitPos + 8, pos[2]);
        reinterpret_cast<SetYawFn>(kUnitSetYaw)(unit, yaw);
        reinterpret_cast<SetHideReasonFn>(kSetHideReason)(unit, kHideSceneChange, true);
        reinterpret_cast<SetHideReasonFn>(kSetHideReason)(unit, kHideParked, true);
        s_parkedByUs = false;
        s_appliedMotion1 = 0xFFFF;
        s_appliedWeapon = 0xFFFFFFFF;
        s_unparks++;
        char room[16];
        enhanced::FormatRoomCode(RoomOf(unit), room);
        enhanced::Log("coop: puppet shown in %s at (%.1f, %.1f, %.1f) flags 0x%08X: %s", room, pos[0], pos[1], pos[2],
                     ReadAt<uint32_t>(unit, kUnitFlags), why);
    }

    // --- Camera zones (coop/unpark.h) ------------------------------------------------------------
    constexpr size_t kSceneCut = 0x10;          // i32: the scene's camera cut (-1 = none yet)
    constexpr size_t kSceneCameraData = 0x9908; // ResourcePtr: the camera zones 0x53F7A0 searches
    // 0x53F7A0 (kCameraFollow): with the scene's cut at -1 it searches every camera zone for pos and
    // sets the cut to the nearest that holds it; returns whether it found one. Its `this` is unused.
    using CameraSearchFn = bool(__thiscall*)(void* camera, void* scene, float* pos);

    // Whether one of the scene's camera zones holds pos: 1 yes, 0 no, -1 can't tell (no camera
    // data, or the search faulted). The scene's cut is left as it was.
    int InCameraZone(void* scene, const float* pos)
    {
        auto s = static_cast<uint8_t*>(scene);
        auto camera = *reinterpret_cast<void**>(kCameraSystem);
        if (s == nullptr || camera == nullptr || ReadAt<void*>(s, kSceneCameraData) == nullptr)
            return -1;
        int32_t saved = ReadAt<int32_t>(s, kSceneCut);
        float p[4] = {pos[0], pos[1], pos[2], 0.0f};
        int r = -1;
        enhanced::Guarded([&]
        {
            WriteAt<int32_t>(s, kSceneCut, -1);
            r = reinterpret_cast<CameraSearchFn>(kCameraFollow)(camera, scene, p) ? 1 : 0;
        });
        WriteAt<int32_t>(s, kSceneCut, saved);
        return r;
    }

    // The cut of the scene's camera zone that holds pos, or -1.
    int32_t CameraCutAt(void* scene, const float* pos)
    {
        auto s = static_cast<uint8_t*>(scene);
        auto camera = *reinterpret_cast<void**>(kCameraSystem);
        if (s == nullptr || camera == nullptr || ReadAt<void*>(s, kSceneCameraData) == nullptr)
            return -1;
        int32_t saved = ReadAt<int32_t>(s, kSceneCut), cut = -1;
        float p[4] = {pos[0], pos[1], pos[2], 0.0f};
        enhanced::Guarded([&]
        {
            WriteAt<int32_t>(s, kSceneCut, -1);
            if (reinterpret_cast<CameraSearchFn>(kCameraFollow)(camera, scene, p))
                cut = ReadAt<int32_t>(s, kSceneCut);
        });
        WriteAt<int32_t>(s, kSceneCut, saved);
        return cut;
    }

    // A demo's end (cRoomPhaseEventDemo_update 0x6081C0, state 2) back in the controlled unit's scene
    // sets the cut that 0x53F7A0 found at its position, without checking that it found one: with the
    // unit outside every camera zone the cut is -1 and 0x618C10 asserts (tsl/array.h:50 at 0x618C94,
    // the Demo 26 crash on the guest). Both of its calls go through this hook, which only changes a cut
    // the game would assert on: to the cut at the partner's position, else 0.
    constexpr uintptr_t kSetCameraCut = 0x618C10; // __thiscall(sSceneInfo*, u32 cut, bool), ret 8
    constexpr uintptr_t kDemoEndCutCallSites[] = {0x608596, 0x60864F};
    using SetCameraCutFn = void(__thiscall*)(void* sceneInfo, uint32_t cut, uint32_t flag);

    void __fastcall Hook_DemoEndCameraCut(void* sceneInfo, void* /*edx*/, uint32_t cut, uint32_t flag)
    {
        if (cut >= enhanced::coop::unpark::kCameraCuts)
        {
            int32_t otherCut = -1;
            enhanced::Guarded([&]
            {
                auto scene = ReadAt<uint8_t*>(sceneInfo, kSceneInfoCurrent);
                auto players = *reinterpret_cast<uint8_t**>(kPlayerManager);
                auto partner = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerPartner) : nullptr;
                if (scene != nullptr && partner != nullptr && SceneOf(partner) == scene)
                    otherCut = CameraCutAt(scene, reinterpret_cast<const float*>(partner + kUnitPos));
                uint32_t safe = enhanced::coop::unpark::SafeCameraCut(cut, otherCut);
                auto ctrl = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
                enhanced::Log("coop: camera: a demo's end found no camera zone at the controlled unit (%.1f, %.1f, %.1f): cut %d (%s) instead of %d",
                             ctrl != nullptr ? ReadAt<float>(ctrl, kUnitPos) : 0.0f, ctrl != nullptr ? ReadAt<float>(ctrl, kUnitPos + 4) : 0.0f,
                             ctrl != nullptr ? ReadAt<float>(ctrl, kUnitPos + 8) : 0.0f, static_cast<int>(safe),
                             otherCut >= 0 ? "the partner's" : "the first", static_cast<int>(cut));
                if (scene != nullptr)
                    WriteAt<int32_t>(scene, kSceneCut, static_cast<int32_t>(safe));
                cut = safe;
            });
            if (cut >= enhanced::coop::unpark::kCameraCuts)
                cut = 0;
        }
        reinterpret_cast<SetCameraCutFn>(kSetCameraCut)(sceneInfo, cut, flag);
    }

    // The room's start (0x60E290, called only at 0x60E0DF) takes the current scene's cut (+0x10) once
    // and passes it to 0x413540, 0x618C10 and 0x626630; 0x618C10 asserts on a cut outside the scene's
    // 20 (the tsl/array.h:50 at 0x618C94 as at a demo's end). It was -1 on the guest after a mid-game
    // join during a grab: the host's record put the guest's Billy where the grab held him, (3169, 222)
    // at tr1e's west end, in no camera zone. (Before the players' nodes were put right, the record
    // spawned no Billy, and the camera followed Rebecca.) A cut the game would assert on becomes the
    // cut at the controlled unit's position, else at the partner's, else 0, before the call.
    constexpr uintptr_t kRoomStartCamera = 0x60E290, kRoomStartCameraCall = 0x60E0DF;
    using RoomStartCameraFn = uint32_t(__fastcall*)(void* phase);

    uint32_t __fastcall Hook_RoomStartCamera(void* phase)
    {
        enhanced::Guarded([&]
        {
            auto sceneInfo = *reinterpret_cast<uint8_t**>(kSceneInfo);
            auto scene = sceneInfo != nullptr ? ReadAt<uint8_t*>(sceneInfo, kSceneInfoCurrent) : nullptr;
            if (scene == nullptr)
                return;
            int32_t cut = ReadAt<int32_t>(scene, kSceneCut);
            if (static_cast<uint32_t>(cut) < enhanced::coop::unpark::kCameraCuts)
                return;
            auto players = *reinterpret_cast<uint8_t**>(kPlayerManager);
            auto ctrl = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
            auto partner = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerPartner) : nullptr;
            int32_t found = -1;
            const char* whose = "the first";
            if (ctrl != nullptr && SceneOf(ctrl) == scene)
            {
                found = CameraCutAt(scene, reinterpret_cast<const float*>(ctrl + kUnitPos));
                whose = "the controlled unit's";
            }
            if (found < 0 && partner != nullptr && SceneOf(partner) == scene)
            {
                found = CameraCutAt(scene, reinterpret_cast<const float*>(partner + kUnitPos));
                whose = "the partner's";
            }
            uint32_t safe = enhanced::coop::unpark::SafeCameraCut(static_cast<uint32_t>(cut), found);
            WriteAt<int32_t>(scene, kSceneCut, static_cast<int32_t>(safe));
            enhanced::Log("coop: camera: the room starts with no camera zone at the controlled unit (%.1f, %.1f, %.1f): cut %d (%s) instead of %d",
                         ctrl != nullptr ? ReadAt<float>(ctrl, kUnitPos) : 0.0f, ctrl != nullptr ? ReadAt<float>(ctrl, kUnitPos + 4) : 0.0f,
                         ctrl != nullptr ? ReadAt<float>(ctrl, kUnitPos + 8) : 0.0f, static_cast<int>(safe), found >= 0 ? whose : "the first",
                         static_cast<int>(cut));
        });
        return reinterpret_cast<RoomStartCameraFn>(kRoomStartCamera)(phase);
    }

    void FillState(const uint8_t* unit, game::PlayerState& st)
    {
        st.character = static_cast<uint8_t>(CharacterOf(unit));
        // M6: a spectator's controlled unit is the other player's character; the state still says
        // who we are (the peer drops states of its own character) and that we spectate.
        bool spectating = enhanced::coop::StorySpectating();
        if (spectating)
            st.character = static_cast<uint8_t>(Opt().character == PlayerCharacter::Billy ? 2 : 1);
        st.frame = s_frameCounter;
        st.timeMs = NowMs();
        auto scene = ReadAt<const uint8_t*>(unit, kUnitScene);
        st.room = scene != nullptr ? ReadAt<int32_t>(scene, kSceneRoom) : -1;
        st.cameraCut = scene != nullptr ? ReadAt<int32_t>(scene, kSceneCameraCut) : -1;
        for (int i = 0; i < 3; i++)
            st.pos[i] = ReadAt<float>(unit, kUnitPos + i * 4);
        st.yaw = YawOf(unit);
        st.motion0 = ReadAt<uint16_t>(unit, kUnitMotion);
        st.motion1 = ReadAt<uint16_t>(unit, kUnitMotion1);
        st.frame0 = ReadAt<float>(unit, kUnitMotionFrame);
        st.frame1 = ReadAt<float>(unit, kUnitMotionFrame1);
        st.speed0 = ReadAt<float>(unit, kUnitMotionSpeed);
        st.weapon = ReadAt<uint32_t>(unit, kUnitWeapon);
        int32_t hp = ReadAt<int32_t>(unit, kUnitHealth);
        st.hp = static_cast<int16_t>(hp < -32768 ? -32768 : hp > 32767 ? 32767 : hp);
        st.maxHp = static_cast<int16_t>(st.character == 2 ? 250 : 150);
        st.status = ReadAt<uint32_t>(unit, kUnitStatus);
        st.condition = static_cast<uint8_t>(ReadAt<uint32_t>(unit, kUnitCondition));
        st.aimDir = static_cast<uint8_t>(ReadAt<uint32_t>(unit, kUnitAimDir));
        auto think = ReadAt<const uint8_t*>(unit, kUnitThink);
        if (think != nullptr)
        {
            st.thinkState = static_cast<uint8_t>(ReadAt<int32_t>(think, 0x08));
            st.thinkSub = static_cast<uint8_t>(ReadAt<int32_t>(think, 0x0C));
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
            auto local = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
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

    void ReceiveMessages()
    {
        if (net::GetState() == net::State::Off)
            return;
        if (s_remoteConnection != net::ConnectionCount())
        {
            s_remote.Reset();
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
            }
            else
                s_rejected++;
        }
    }

    const char* CharName(int c)
    {
        return c == 2 ? "Billy" : c == 1 ? "Rebecca" : "?";
    }

    void UpdateStatus(bool overlay)
    {
        const auto& cfg = enhanced::coop::GetConfig();
        char line[160];
        const char* role = cfg.role == net::Role::Host ? "host" : "guest";
        auto state = net::GetState();
        if (state == net::State::Connected)
        {
            char where[32] = "no data";
            if (s_remote.Count() > 0)
            {
                const auto& st = s_remote.Latest();
                char room[16];
                enhanced::FormatRoomCode(st.room, room);
                bool here = false;
                enhanced::Guarded([&]
                {
                    auto players = Players();
                    auto local = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
                    here = local != nullptr && RoomOf(local) == st.room;
                });
                std::snprintf(where, sizeof(where), "%s %s%s", CharName(st.character), room, here ? " (here)" : "");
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
        std::memcpy(BiorandDebugState.status, line, sizeof(BiorandDebugState.status));
        BiorandDebugState.status[sizeof(BiorandDebugState.status) - 1] = '\0';
        if (overlay)
            enhanced::debugdraw::SetStatus(line);
    }

    // BiorandDebugState (debug_state.h), every frame; the status line every 10 frames (UpdateStatus).
    void UpdateDebugState()
    {
        auto& d = BiorandDebugState;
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
                         "remote %s | driven %d parks %u unparks %u motion sets %u resyncs %u",
                         net::StateText(), net::RttMs(), static_cast<unsigned>(net::PacketsLost()), s_sent, s_sendRate,
                         s_received, s_recvRate, s_rejected, room, NetDriven() ? 1 : 0, s_parks, s_unparks,
                         s_motionSets, s_resyncs);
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
    constexpr uintptr_t kShapeOverlapCall = 0x5285E8;
    constexpr uintptr_t kShapeOverlap = 0x521D20;
    using PushOutFn = bool(__thiscall*)(void* unit, float* move);
    using ShapeOverlapFn = uint32_t(__thiscall*)(void* unit, void* shape);
    constexpr size_t kUnitShapes = 0x10A0;           // 20 hit shapes, 0x50 each: +0x00 owner, +0x30 radius, +0x44 weight
    constexpr size_t kShapeStride = 0x50;
    constexpr int kShapeCount = 20;
    constexpr size_t kShapeRadius = 0x30;
    constexpr uintptr_t kMainPtr = 0xE2D904;         // sMain*: +0x68 f32 frame delta (target frames)
    enhanced::coop::push::Policy s_push;
    float s_pushMove[2];                             // the local player's own move, last push-out
    int s_pushRoom = -1, s_pushRemoteRoom = -1;      // the rooms the two players are in, and since when (who came in last)
    uint32_t s_pushRoomMs, s_pushRemoteRoomMs;
    bool s_pushPresent;                              // the puppet was here last frame

    // The network drives `unit` as the partner puppet (its position is written every frame).
    bool IsDrivenPuppet(const void* unit)
    {
        if (!s_driven || unit == nullptr || !NetPartner() || enhanced::coop::StorySpectating())
            return false;
        auto players = Players();
        return players != nullptr && ReadAt<void*>(players, kPlayerPartner) == unit;
    }

    float HitRadius(const uint8_t* unit)
    {
        float r = 0.0f;
        for (int i = 0; i < kShapeCount; ++i)
        {
            const uint8_t* shape = unit + kUnitShapes + i * kShapeStride;
            if (ReadAt<const void*>(shape, 0) == unit)
            {
                float v = ReadAt<float>(shape, kShapeRadius);
                r = v > r && v < 1000.0f ? v : r;
            }
        }
        return r;
    }

    bool __fastcall Hook_PushOut(void* unit, void* /*edx*/, float* move)
    {
        // The puppet's own push-out: its position comes from the network, a push would only make it
        // jitter (and with the controlled player it takes the whole overlap).
        if (IsDrivenPuppet(unit))
            return false;
        auto players = Players();
        if (move == nullptr || !s_driven || players == nullptr || ReadAt<void*>(players, kPlayerControlled) != unit)
            return reinterpret_cast<PushOutFn>(kPushOut)(unit, move);
        s_pushMove[0] = move[0];
        s_pushMove[1] = move[2];
        bool pushed = reinterpret_cast<PushOutFn>(kPushOut)(unit, move);
        if (s_push.Current() == enhanced::coop::push::Mode::GiveWay)
        {
            // Stepping away from the puppet, through the stage collision that follows.
            auto main = *reinterpret_cast<uint8_t**>(kMainPtr);
            float delta = main != nullptr ? ReadAt<float>(main, 0x68) : 1.0f;
            delta = delta > 0.0f && delta < 4.0f ? delta : 1.0f;
            move[0] += s_push.Step()[0] * delta;
            move[2] += s_push.Step()[1] * delta;
            pushed = true;
        }
        return pushed;
    }

    uint32_t __fastcall Hook_ShapeOverlap(void* unit, void* /*edx*/, void* shape)
    {
        // The put-back after the stage collision: not for the puppet (its position is the remote's).
        if (IsDrivenPuppet(unit))
            return 0;
        return reinterpret_cast<ShapeOverlapFn>(kShapeOverlap)(unit, shape);
    }

    // Every driven frame (DrivePuppet): whether the puppet is solid for the local player.
    void UpdatePlayerPush(uint8_t* puppet, bool present, const game::PlayerState& remote)
    {
        auto players = Players();
        auto local = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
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
        uint32_t bits = ReadAt<uint32_t>(puppet, kUnitCollisionBits);
        if (!Opt().playerCollision)
        {
            // player_collision=0 (M5): the players walk through each other.
            if (!(bits & 1))
                reinterpret_cast<BitsFn>(kSetSolidOff)(puppet, 1);
            return;
        }
        enhanced::coop::push::Frame f;
        f.present = present && SceneOf(local) != nullptr && SceneOf(local) == SceneOf(puppet);
        f.nowMs = now;
        if (f.present)
        {
            f.local[0] = ReadAt<float>(local, kUnitPos);
            f.local[1] = ReadAt<float>(local, kUnitPos + 8);
            f.puppet[0] = ReadAt<float>(puppet, kUnitPos);
            f.puppet[1] = ReadAt<float>(puppet, kUnitPos + 8);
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
            auto think = ReadAt<const uint8_t*>(local, kUnitThink);
            int32_t thinkState = think != nullptr ? ReadAt<int32_t>(think, 0x08) : 0;
            f.held = (ReadAt<uint32_t>(local, kUnitCollisionBits) & kCollisionHeld) != 0 || thinkState == 2 || thinkState == 3 ||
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
            reinterpret_cast<BitsFn>(kSetSolidOn)(puppet, 1);
        else if (!solid && !(bits & 1))
            reinterpret_cast<BitsFn>(kSetSolidOff)(puppet, 1);
    }

    // Drives the partner from the remote state (think hook, the unit is in a scene).
    void DrivePuppet(uint8_t* unit)
    {
        game::PlayerState t;
        if (!s_remote.Sample(NowMs(), static_cast<uint32_t>(Opt().interpDelayMs), t))
            return;
        // Grabs (M5): an enemy this PC runs writes the puppet's grab phase (0x517340) and takes
        // life with setLife; both go to the remote player's PC.
        {
            uint32_t phase = ReadAt<uint32_t>(unit, kUnitGrabPhase);
            int32_t now = ReadAt<int32_t>(unit, kUnitHealth);
            int damage = s_puppetHpWritten > 0 && now < s_puppetHpWritten && phase != 0 ? s_puppetHpWritten - now : 0;
            if (phase != s_puppetGrabPhase || damage > 0)
            {
                if (auto enemyUnit = ReadAt<void*>(unit, kUnitAttacker))
                    enhanced::coop::EnemyPuppetGrab(enemyUnit, phase, damage);
                s_puppetGrabPhase = phase;
            }
        }
        // The damage and grab bits (+0x16EC 0x300), status and grab phase follow the remote player's
        // state (puppet_held.h): the puppet's own damage states never run, so nothing else clears them.
        {
            enhanced::coop::held::Frame hf;
            hf.remoteHeld = (s_remote.Latest().flags & (game::kStateDamage | game::kStateDying)) != 0;
            hf.bits = ReadAt<uint32_t>(unit, kUnitCollisionBits);
            hf.phase = ReadAt<uint32_t>(unit, kUnitGrabPhase);
            hf.nowMs = NowMs();
            auto a = s_held.Update(hf);
            if (a.setBits)
                reinterpret_cast<BitsFn>(kSetSolidOff)(unit, enhanced::coop::held::kHeldBits);
            else if (a.clearBits)
                reinterpret_cast<BitsFn>(kSetSolidOn)(unit, enhanced::coop::held::kHeldBits);
            uint32_t status = 0, phase = 0;
            if (a.release)
            {
                ReleaseDamageState(unit, status, phase);
                s_puppetGrabPhase = 0; // not a grab event: the enemy didn't write it
            }
            if (a.changed)
                enhanced::Log("coop: puppet %s (%s): bits 0x%X -> 0x%X%s", a.held ? "held" : "free",
                             enhanced::coop::held::WhyText(s_held.LastWhy()), hf.bits & enhanced::coop::held::kHeldBits,
                             ReadAt<uint32_t>(unit, kUnitCollisionBits) & enhanced::coop::held::kHeldBits,
                             a.release ? "; status and grab phase released" : "");
            if (a.release && (status != 0 || phase != 0))
                enhanced::Log("coop: puppet released: status 0x%X and grab phase %u cleared", status, phase);
        }
        // HP: the remote HP, kept above 0 here (only the owner's PC may kill its character).
        int32_t hp = t.hp > 0 ? t.hp : 1;
        if (ReadAt<int32_t>(unit, kUnitHealth) != hp)
            WriteAt<int32_t>(unit, kUnitHealth, hp);
        s_puppetHpWritten = hp;
        if (s_parkedByUs || t.room != RoomOf(unit))
        {
            // Hidden (or about to be): kept far below the floor.
            if (s_parkedByUs && SceneOf(unit) != nullptr)
            {
                WriteAt<float>(unit, kUnitPos + 0, s_parkPos[0]);
                WriteAt<float>(unit, kUnitPos + 4, s_parkPos[1]);
                WriteAt<float>(unit, kUnitPos + 8, s_parkPos[2]);
            }
            UpdatePlayerPush(unit, false, t);
            return;
        }
        WriteAt<float>(unit, kUnitPos + 0, t.pos[0]);
        WriteAt<float>(unit, kUnitPos + 4, t.pos[1]);
        WriteAt<float>(unit, kUnitPos + 8, t.pos[2]);
        reinterpret_cast<SetYawFn>(kUnitSetYaw)(unit, t.yaw);
        UpdatePlayerPush(unit, true, t);
        if (Opt().puppetMotion != 0 && t.motion0 != 0xFFFF)
        {
            uint16_t cur = ReadAt<uint16_t>(unit, kUnitMotion);
            uint16_t want = Opt().puppetMotion == 1 ? t.motion0 : static_cast<uint16_t>((cur & 0xFF00) | (t.motion0 & 0xFF));
            if (want != cur)
            {
                if (enhanced::coop::RemoteMotionOk(unit, want, "puppet"))
                {
                    reinterpret_cast<SetMotionFn>(kUnitSetMotionLayer0)(unit, want, 0, 4.0f, t.frame0);
                    s_motionSets++;
                }
            }
            else
            {
                float length = ReadAt<float>(unit, kUnitMotionLast) + 1.0f;
                if (game::FrameDistance(ReadAt<float>(unit, kUnitMotionFrame), t.frame0, length) > 8.0f)
                {
                    reinterpret_cast<SetMotionFn>(kUnitSetMotionLayer0)(unit, want, 0, 2.0f, t.frame0);
                    s_resyncs++;
                }
            }
            if (Opt().puppetMotion == 1 && t.motion1 != s_appliedMotion1)
            {
                // 0xFFFF clears layer 1 (as the game's setMotion does).
                if (t.motion1 == game::kNoMotion || enhanced::coop::RemoteMotionOk(unit, t.motion1, "puppet layer 1"))
                    reinterpret_cast<SetMotionLayerFn>(kSetMotionLayer)(unit, 1, t.motion1, 0, 4.0f, t.frame1);
                s_appliedMotion1 = t.motion1;
            }
        }
        if (Opt().puppetWeapon && t.weapon != s_appliedWeapon)
        {
            if (t.weapon != ReadAt<uint32_t>(unit, kUnitWeapon) && enhanced::coop::RemoteWeaponOk(t.weapon, "puppet"))
            {
                enhanced::Log("coop: puppet weapon %u -> %u", ReadAt<uint32_t>(unit, kUnitWeapon), t.weapon);
                reinterpret_cast<SetWeaponFn>(kSetWeapon)(unit, t.weapon);
            }
            s_appliedWeapon = t.weapon;
        }
        if (s_frame - s_puppetLogFrame >= 300)
        {
            s_puppetLogFrame = s_frame;
            enhanced::Log("coop: puppet at (%.1f, %.1f, %.1f) yaw %.1f motion 0x%04X frame %.1f (remote 0x%04X %.1f) hp %d "
                         "weapon %u (remote %u) remote flags 0x%X think %u/%u",
                         t.pos[0], t.pos[1], t.pos[2], t.yaw * 57.29578f, ReadAt<uint16_t>(unit, kUnitMotion),
                         ReadAt<float>(unit, kUnitMotionFrame), t.motion0, t.frame0, hp, ReadAt<uint32_t>(unit, kUnitWeapon),
                         t.weapon, t.flags, t.thinkState, t.thinkSub);
        }
    }

    // Playable frames: parks the puppet while the remote player is in another room, brings it in
    // when they are in the same room, and gives a parked partner back when the AI takes over.
    void ReconcilePuppet(uint8_t* players)
    {
        auto local = ReadAt<uint8_t*>(players, kPlayerControlled);
        auto partner = ReadAt<uint8_t*>(players, kPlayerPartner);
        if (local == nullptr || partner == nullptr || SceneOf(local) == nullptr)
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
            if (!driven && (ReadAt<uint32_t>(partner, kUnitCollisionBits) & 1))
                reinterpret_cast<BitsFn>(kSetSolidOn)(partner, 1); // the AI's partner is solid again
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
            if (s_parkedByUs)
            {
                if (SceneOf(partner) == SceneOf(local))
                {
                    // Back to the AI, next to the local player.
                    float yaw = YawOf(local);
                    float pos[3] = {ReadAt<float>(local, kUnitPos) + 120.0f * std::cos(yaw),
                                    ReadAt<float>(local, kUnitPos + 4),
                                    ReadAt<float>(local, kUnitPos + 8) - 120.0f * std::sin(yaw)};
                    Unpark(partner, SceneOf(local), pos, yaw, "the AI takes over");
                }
                else
                {
                    // In another loaded room: the vanilla "stayed behind" partner, back where it was hidden.
                    WriteAt<float>(partner, kUnitPos + 0, s_parkPos[0]);
                    WriteAt<float>(partner, kUnitPos + 4, s_parkPos[1] + kParkDepth);
                    WriteAt<float>(partner, kUnitPos + 8, s_parkPos[2]);
                    reinterpret_cast<SetHideReasonFn>(kSetHideReason)(partner, kHideParked, true);
                    s_parkedByUs = false;
                    enhanced::Log("coop: puppet unhidden in its own room: the AI takes over");
                }
            }
            return;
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
    constexpr uintptr_t kDamage = 0x512570;
    constexpr uintptr_t kDamageSlots[] = {0xCCFD10 + 0x88, 0xCCF900 + 0x88, 0xCCF5A0 + 0x88, 0xCCFA50 + 0x88};
    using DamageFn = uint32_t(__thiscall*)(void* unit, void* attacker, float* hitPos, uint32_t group, uint32_t index,
                                           uint32_t extra);
    int32_t s_puppetHp = -1;
    void* s_puppetHpUnit;

    uint32_t __fastcall Hook_Damage(void* unit, void* /*edx*/, void* attacker, float* hitPos, uint32_t group,
                                    uint32_t index, uint32_t extra)
    {
        int routed = enhanced::coop::EnemyPlayerDamage(unit, attacker, hitPos, group, index);
        if (routed >= 0)
            return static_cast<uint32_t>(routed);
        auto players = Players();
        bool puppet = Opt().partner == PartnerMode::Puppet || (NetPartner() && s_driven);
        if (puppet && Opt().puppetNoDamage && players != nullptr && ReadAt<void*>(players, kPlayerPartner) == unit)
        {
            enhanced::Log("coop: puppet hit dropped: attacker %p (vtable 0x%08X) group %u index %u extra %u hp %d",
                         attacker, attacker != nullptr ? *static_cast<uint32_t*>(attacker) : 0u, group, index, extra,
                         ReadAt<int32_t>(unit, kUnitHealth));
            return 0;
        }
        return reinterpret_cast<DamageFn>(kDamage)(unit, attacker, hitPos, group, index, extra);
    }

    // The partner's think. With partner=network (while connected) or partner=puppet the AI does not
    // run and the unit is placed instead.
    void __fastcall Hook_SubThink(void* think, void* /*edx*/, void* unit)
    {
        auto players = Players();
        bool partner = players != nullptr && ReadAt<void*>(players, kPlayerPartner) == unit;
        if (partner && NetPartner() && !enhanced::coop::StorySpectating())
        {
            if (!NetDriven())
            {
                s_realSubThink(think, unit);
                return;
            }
            enhanced::Guarded([&] { DrivePuppet(static_cast<uint8_t*>(unit)); });
            return;
        }
        if (Opt().partner != PartnerMode::Puppet || !partner)
        {
            s_realSubThink(think, unit);
            return;
        }
        enhanced::Guarded([&]
        {
            auto players = Players();
            if (players == nullptr)
                return;
            auto local = ReadAt<uint8_t*>(players, kPlayerControlled);
            if (local == nullptr)
                return;
            if (Opt().puppetNoDamage)
            {
                if (s_puppetHpUnit != unit)
                {
                    s_puppetHpUnit = unit;
                    s_puppetHp = ReadAt<int32_t>(unit, kUnitHealth);
                }
                int32_t hp = ReadAt<int32_t>(unit, kUnitHealth);
                if (hp != s_puppetHp)
                {
                    enhanced::Log("coop: puppet hp %d -> %d by the game; set back", s_puppetHp, hp);
                    WriteAt<int32_t>(unit, kUnitHealth, s_puppetHp);
                }
            }
            Sample t;
            if (!PuppetTarget(local, t) || t.room != RoomOf(local) || RoomOf(unit) != t.room)
                return;
            WriteAt<float>(unit, kUnitPos + 0, t.x);
            WriteAt<float>(unit, kUnitPos + 4, t.y);
            WriteAt<float>(unit, kUnitPos + 8, t.z);
            reinterpret_cast<SetYawFn>(kUnitSetYaw)(unit, t.yaw);
            if (Opt().puppetMotion != 0 && t.motion != 0xFFFF)
            {
                uint16_t cur = ReadAt<uint16_t>(unit, kUnitMotion);
                uint16_t want = Opt().puppetMotion == 1 ? t.motion
                                                        : static_cast<uint16_t>((cur & 0xFF00) | (t.motion & 0xFF));
                if (want != cur)
                {
                    reinterpret_cast<SetMotionFn>(kUnitSetMotionLayer0)(unit, want, 0, 4.0f, t.frame);
                    enhanced::Log("coop: puppet motion 0x%04X -> 0x%04X (local 0x%04X frame %.1f) now 0x%04X", cur, want,
                                 t.motion, t.frame, ReadAt<uint16_t>(unit, kUnitMotion));
                }
            }
            if (s_frame - s_puppetLogFrame >= 120)
            {
                s_puppetLogFrame = s_frame;
                enhanced::Log("coop: puppet partner at (%.1f, %.1f, %.1f) yaw %.1f motion 0x%04X", t.x, t.y, t.z,
                             t.yaw * 57.29578f, ReadAt<uint16_t>(unit, kUnitMotion));
            }
        });
    }

    // M6 spectating: this player's character is out of play (a new game before Billy joins), and
    // the controlled unit here is the other player's character. Its think's per-frame state
    // function (cPlayerThink vtable +0x14, which reads the pad) is skipped and the unit is placed
    // from the other player's states instead, as the partner puppet is (DrivePuppet).
    constexpr uintptr_t kThinkSlot = 0xCCBBE8 + 0x14;
    constexpr uintptr_t kThink = 0x5077E0;           // __thiscall(cPlayerThink*, uPlayer*), ret 4
    using ThinkFn = void(__thiscall*)(void* think, void* unit);
    uint16_t s_specMotion1 = 0xFFFF;
    uint32_t s_specWeapon = 0xFFFFFFFF;
    uint32_t s_specLogFrame;

    void DriveSpectated(uint8_t* unit)
    {
        game::PlayerState t;
        if (!s_remote.Sample(NowMs(), static_cast<uint32_t>(Opt().interpDelayMs), t) || t.room != RoomOf(unit))
            return; // the other player is elsewhere: the story glue warps us after it
        int32_t hp = t.hp > 0 ? t.hp : 1;
        if (ReadAt<int32_t>(unit, kUnitHealth) != hp)
            WriteAt<int32_t>(unit, kUnitHealth, hp);
        WriteAt<float>(unit, kUnitPos + 0, t.pos[0]);
        WriteAt<float>(unit, kUnitPos + 4, t.pos[1]);
        WriteAt<float>(unit, kUnitPos + 8, t.pos[2]);
        reinterpret_cast<SetYawFn>(kUnitSetYaw)(unit, t.yaw);
        if (t.motion0 != 0xFFFF)
        {
            uint16_t cur = ReadAt<uint16_t>(unit, kUnitMotion);
            if (t.motion0 != cur)
            {
                if (enhanced::coop::RemoteMotionOk(unit, t.motion0, "spectating"))
                    reinterpret_cast<SetMotionFn>(kUnitSetMotionLayer0)(unit, t.motion0, 0, 4.0f, t.frame0);
            }
            else
            {
                float length = ReadAt<float>(unit, kUnitMotionLast) + 1.0f;
                if (game::FrameDistance(ReadAt<float>(unit, kUnitMotionFrame), t.frame0, length) > 8.0f)
                    reinterpret_cast<SetMotionFn>(kUnitSetMotionLayer0)(unit, t.motion0, 0, 2.0f, t.frame0);
            }
            if (t.motion1 != s_specMotion1)
            {
                if (t.motion1 == game::kNoMotion || enhanced::coop::RemoteMotionOk(unit, t.motion1, "spectating layer 1"))
                    reinterpret_cast<SetMotionLayerFn>(kSetMotionLayer)(unit, 1, t.motion1, 0, 4.0f, t.frame1);
                s_specMotion1 = t.motion1;
            }
        }
        if (t.weapon != s_specWeapon)
        {
            if (t.weapon != ReadAt<uint32_t>(unit, kUnitWeapon) && enhanced::coop::RemoteWeaponOk(t.weapon, "spectating"))
                reinterpret_cast<SetWeaponFn>(kSetWeapon)(unit, t.weapon);
            s_specWeapon = t.weapon;
        }
        if (s_frame - s_specLogFrame >= 300)
        {
            s_specLogFrame = s_frame;
            enhanced::Log("coop: story: spectating: %s at (%.1f, %.1f, %.1f) motion 0x%04X hp %d", CharName(t.character), t.pos[0],
                         t.pos[1], t.pos[2], t.motion0, hp);
        }
    }

    void __fastcall Hook_ControlledThink(void* think, void* /*edx*/, void* unit)
    {
        auto players = Players();
        if (enhanced::coop::StorySpectating() && players != nullptr && ReadAt<void*>(players, kPlayerControlled) == unit && NetAlive())
        {
            enhanced::Guarded([&] { DriveSpectated(static_cast<uint8_t*>(unit)); });
            return;
        }
        reinterpret_cast<ThinkFn>(kThink)(think, unit);
    }

    // sApp: the main loop skips frames while +0x20 is 0 and the window is not focused.
    constexpr uintptr_t kApp = 0xE2D82C;
    constexpr size_t kAppRunInBackground = 0x20;

    DWORD WINAPI BackgroundThread(LPVOID)
    {
        bool logged = false;
        bool setByUs = false;
        for (;;)
        {
            enhanced::Guarded([&]
            {
                auto app = *reinterpret_cast<uint8_t**>(kApp);
                // M19: a session that ended gives the game back its own rule (pause while unfocused).
                if (!Opt().background)
                {
                    if (setByUs && app != nullptr)
                        app[kAppRunInBackground] = 0;
                    setByUs = false;
                    return;
                }
                if (app != nullptr && app[kAppRunInBackground] == 0)
                {
                    setByUs = true;
                    app[kAppRunInBackground] = 1;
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

    // Read-only poll of the game-state flags (sGameState +0x50) and the room phase (sRoomControl +0xCC).
    DWORD WINAPI FlagWatchThread(LPVOID)
    {
        uint32_t last = 0xFFFFFFFF;
        for (;;)
        {
            uint32_t flags = 0, phase = 0xFFFFFFFF;
            bool ok = enhanced::Guarded([&]
            {
                auto gs = *reinterpret_cast<uint8_t**>(kGameState);
                if (gs != nullptr)
                    flags = ReadAt<uint32_t>(gs, kGameStateFlags);
                auto rc = *reinterpret_cast<uint8_t**>(0xDCBEB4);
                if (rc != nullptr)
                    phase = ReadAt<uint32_t>(rc, 0xCC);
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
    constexpr uintptr_t kOpSubDelete = 0x56FDD0;     // int __cdecl(thread*): thread NULL runs it outside a script
    constexpr uintptr_t kArrange = 0xDCC010;         // sArrange*
    constexpr uintptr_t kArrangeFindNode = 0x40FFC0; // __thiscall(sArrange*, room, u8 type, u8 id) -> slot or -1
    constexpr uintptr_t kRemoveChara = 0x61B100;     // __thiscall(sSceneInfo*, unit)
    constexpr uintptr_t kGameChara = 0xDCC0D0;       // sGameChara*
    constexpr uintptr_t kDeleteUnit = 0x51F460;      // __thiscall(sGameChara*, unit)
    void DeleteOwnCharacter(uint8_t* unit)
    {
        auto arrange = *reinterpret_cast<void**>(kArrange);
        using FindNodeFn = int(__thiscall*)(void*, uint32_t, uint8_t, uint8_t);
        int node = arrange != nullptr ? reinterpret_cast<FindNodeFn>(kArrangeFindNode)(arrange, 0x9C, 5, 0xFF) : -1;
        char room[16];
        enhanced::FormatRoomCode(RoomOf(unit), room);
        if (node >= 0)
        {
            enhanced::Log("coop: story: %s is deleted here as in single-player (SubDelete; in %s, respawn node %d)",
                         CharacterOf(unit) == 2 ? "Billy" : "Rebecca", room, node);
            reinterpret_cast<int(__cdecl*)(void*)>(kOpSubDelete)(nullptr);
        }
        else
        {
            enhanced::Log("coop: story: %s is deleted here as in single-player (in %s; the arrange came by shared state)",
                         CharacterOf(unit) == 2 ? "Billy" : "Rebecca", room);
            reinterpret_cast<void(__thiscall*)(void*, void*)>(kRemoveChara)(*reinterpret_cast<void**>(kSceneInfo), unit);
            reinterpret_cast<void(__thiscall*)(void*, void*)>(kDeleteUnit)(*reinterpret_cast<void**>(kGameChara), unit);
        }
        auto players = Players();
        enhanced::Log("coop: story: after the delete: controlled %p, partner %p", ReadAt<void*>(players, kPlayerControlled),
                     ReadAt<void*>(players, kPlayerPartner));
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
        void* partner = players != nullptr ? ReadAt<void*>(players, kPlayerPartner) : nullptr;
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
    bool UpdateSpectatorOwnUnit(uint8_t* players, bool spectating)
    {
        auto ctrl = ReadAt<uint8_t*>(players, kPlayerControlled);
        auto partner = ReadAt<uint8_t*>(players, kPlayerPartner);
        int own = Opt().character == PlayerCharacter::Billy ? 2 : 1;
        if (spectating)
        {
            if (partner == nullptr || CharacterOf(partner) != own || ctrl == nullptr)
                return false;
            if (enhanced::coop::StorySpectatorDeleted())
            {
                DeleteOwnCharacter(partner);
                return false;
            }
            if (s_spectateParked != partner)
            {
                Park(partner, "this player spectates");
                s_spectateParked = partner;
            }
            WriteAt<float>(partner, kUnitPos + 0, s_parkPos[0]);
            WriteAt<float>(partner, kUnitPos + 4, s_parkPos[1]);
            WriteAt<float>(partner, kUnitPos + 8, s_parkPos[2]);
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
        uint8_t* ownUnit = partner == s_spectateParked ? partner : ctrl == s_spectateParked ? ctrl : nullptr;
        uint8_t* other = ownUnit == partner ? ctrl : partner;
        if (ownUnit != nullptr && other != nullptr && SceneOf(other) != nullptr)
        {
            // The spot must lie in a camera zone of the scene: a demo's end looks the camera up at
            // the controlled unit's position and asserts without one (coop/unpark.h).
            void* scene = SceneOf(other);
            float ownPos[3] = {ReadAt<float>(ownUnit, kUnitPos), ReadAt<float>(ownUnit, kUnitPos + 4), ReadAt<float>(ownUnit, kUnitPos + 8)};
            float otherPos[3] = {ReadAt<float>(other, kUnitPos), ReadAt<float>(other, kUnitPos + 4), ReadAt<float>(other, kUnitPos + 8)};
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
    void CheckThinks(uint8_t* players, const char* when)
    {
        bool bad = false;
        char line[256];
        size_t n = 0;
        line[0] = '\0';
        for (size_t slot : {kPlayerControlled, kPlayerPartner})
        {
            auto unit = ReadAt<uint8_t*>(players, slot);
            auto think = unit != nullptr ? ReadAt<uint8_t*>(unit, kUnitThink) : nullptr;
            auto owner = think != nullptr ? ReadAt<uint8_t*>(think, 4) : nullptr;
            if (unit != nullptr && think != nullptr && owner != unit)
                bad = true;
            n += std::snprintf(line + n, sizeof(line) - n, " %s %p think %p owner %p state %d;", slot == kPlayerControlled ? "ctrl" : "partner",
                               unit, think, owner, think != nullptr ? ReadAt<int32_t>(think, 8) : -1);
        }
        if (bad != s_thinksBad || (when != nullptr && when[0] != '\0'))
            enhanced::Log("coop: thinks %s%s%s:%s", bad ? "INCONSISTENT" : "ok", when != nullptr && when[0] ? " " : "", when != nullptr ? when : "", line);
        s_thinksBad = bad;
    }

    // Makes the configured character the controlled one, the way CharChange2 does within one scene.
    void ApplyCharacter(uint8_t* players)
    {
        int desired = DesiredMode();
        auto ctrl = ReadAt<uint8_t*>(players, kPlayerControlled);
        auto partner = ReadAt<uint8_t*>(players, kPlayerPartner);
        if (desired < 0 || ctrl == nullptr || partner == nullptr || CharacterOf(ctrl) == desired)
            return;
        enhanced::Log("coop: swapPlayer(%d): controlled %s -> %s", desired, CharacterOf(ctrl) == 2 ? "billy" : "rebecca",
                     desired == 2 ? "billy" : "rebecca");
        reinterpret_cast<SwapPlayerFn>(kSwapPlayer)(players, desired);
        reinterpret_cast<VoidThisFn>(kPlayerRefresh)(players);
        ctrl = ReadAt<uint8_t*>(players, kPlayerControlled);
        partner = ReadAt<uint8_t*>(players, kPlayerPartner);
        auto camera = *reinterpret_cast<void**>(kCameraSystem);
        auto getScene = reinterpret_cast<GetSceneFn>(kUnitGetScene);
        if (camera != nullptr && ctrl != nullptr && partner != nullptr && getScene(ctrl) == getScene(partner))
            reinterpret_cast<CameraFollowFn>(kCameraFollow)(camera, getScene(ctrl),
                                                            reinterpret_cast<float*>(ctrl + kUnitPos));
        enhanced::Log("coop: controlled is now %s (unit %p), partner %p", CharacterOf(ctrl) == 2 ? "billy" : "rebecca",
                     ctrl, partner);
        CheckThinks(players, "after the swap");
    }

    void LogState(uint8_t* players)
    {
        auto gs = *reinterpret_cast<uint8_t**>(kGameState);
        uint32_t flags = gs != nullptr ? ReadAt<uint32_t>(gs, kGameStateFlags) : 0;
        if (flags != s_lastGameFlags)
        {
            enhanced::Log("coop: game-state flags 0x%08X (bit 14 %s)", flags, (flags & 0x4000) ? "SET" : "clear");
            s_lastGameFlags = flags;
        }
        if (Opt().stateLog <= 0 || s_frame % static_cast<uint32_t>(Opt().stateLog) != 0)
            return;
        auto ctrl = ReadAt<uint8_t*>(players, kPlayerControlled);
        auto partner = ReadAt<uint8_t*>(players, kPlayerPartner);
        if (ctrl == nullptr)
            return;
        char room[16];
        enhanced::FormatRoomCode(RoomOf(ctrl), room);
        auto gameUnit = *reinterpret_cast<uint8_t**>(kGameUnit);
        enhanced::Log("coop: state f=%u pause=0x%04X %s %s pos=(%.1f,%.1f,%.1f) yaw=%.1f motion=0x%04X m+4=%.3f hp=%d team=%u"
                     " partner=%s pos=(%.1f,%.1f,%.1f) motion=0x%04X",
                     s_frame, gameUnit != nullptr ? ReadAt<uint32_t>(gameUnit, kGameUnitPauseModes) : 0xFFFFu,
                     CharacterOf(ctrl) == 2 ? "billy" : "rebecca", room, ReadAt<float>(ctrl, kUnitPos),
                     ReadAt<float>(ctrl, kUnitPos + 4), ReadAt<float>(ctrl, kUnitPos + 8), YawOf(ctrl) * 57.29578f,
                     ReadAt<uint16_t>(ctrl, kUnitMotion), ReadAt<float>(ctrl, kUnitMotionFrame),
                     ReadAt<int32_t>(ctrl, kUnitHealth), ReadAt<uint8_t>(players, kPlayerTeamMode),
                     partner != nullptr ? (CharacterOf(partner) == 2 ? "billy" : "rebecca") : "none",
                     partner != nullptr ? ReadAt<float>(partner, kUnitPos) : 0.0f,
                     partner != nullptr ? ReadAt<float>(partner, kUnitPos + 4) : 0.0f,
                     partner != nullptr ? ReadAt<float>(partner, kUnitPos + 8) : 0.0f,
                     partner != nullptr ? ReadAt<uint16_t>(partner, kUnitMotion) : 0);
    }

    // --- M16: the inventory and the map in co-op (menu_pause.h) -----------------------------------

    const char* MenuName(enhanced::coop::menu::Kind k)
    {
        return k == enhanced::coop::menu::Kind::Map ? "map" : "inventory";
    }

    // Every late frame: in an inventory or map opened over the room's main phase, pause modes 7 and 8
    // follow the co-op rule; a running menu takes in and applies the messages as a playable frame does
    // (the shared state, enemies, hits, grabs, and the puppet); an interrupt pauses and closes it.
    void UpdateMenuPause()
    {
        namespace menu = enhanced::coop::menu;
        menu::Frame f;
        uint8_t* players = nullptr;
        int localRoom = -1, depth = -1, below = -1, phase = -1;
        bool ok = enhanced::Guarded([&]
        {
            auto rc = *reinterpret_cast<uint8_t**>(kRoomControl);
            players = Players();
            if (rc == nullptr || players == nullptr)
                return;
            phase = ReadAt<int32_t>(rc, kRoomPhase);
            depth = ReadAt<int32_t>(rc, kRoomPhaseDepth);
            below = depth >= 1 && depth <= 8 ? ReadAt<int32_t>(rc, kRoomPhaseStack + static_cast<size_t>(depth - 1) * 4) : -1;
            auto subMenu = *reinterpret_cast<uint8_t**>(kSubMenu);
            int subMode = subMenu != nullptr ? ReadAt<int32_t>(subMenu, kSubMenuMode) : menu::kSubMenuClosed;
            f.menu = menu::KindOf(phase, below, subMode != menu::kSubMenuClosed);
            auto local = ReadAt<uint8_t*>(players, kPlayerControlled);
            if (f.menu == menu::Kind::None || local == nullptr)
            {
                f.menu = menu::Kind::None;
                return;
            }
            localRoom = RoomOf(local);
            f.hp = ReadAt<int32_t>(local, kUnitHealth);
            if (auto think = ReadAt<const uint8_t*>(local, kUnitThinkPtr))
            {
                f.thinkState = ReadAt<int32_t>(think, 0x08);
                f.thinkSub = ReadAt<int32_t>(think, 0x0C);
            }
            bool session = enhanced::coop::GetConfig().session;
            f.otherHere = session && NetPartner() &&
                          menu::OtherPlayerHere(NetAlive(), localRoom, NetAlive() ? s_remote.Latest().room : -1, enhanced::coop::RemotePlayerSpectating());
            f.gameOverPending = session && enhanced::coop::SyncRemoteGameOverPending();
        });
        if (!ok)
            return;
        uint32_t now = NowMs();
        auto before = s_menuPause.Menu();
        auto st = s_menuPause.Update(f, now);
        auto kind = f.menu != menu::Kind::None ? f.menu : before;
        if (st.setPause)
            enhanced::Guarded([&]
            {
                auto gu = *reinterpret_cast<uint8_t**>(kGameUnit);
                if (gu == nullptr)
                    return;
                for (int mode : kMenuPauseModes)
                {
                    bool on = (ReadAt<uint32_t>(gu, kGameUnitPauseModes) >> mode & 1) != 0;
                    if (on != st.pause)
                    {
                        reinterpret_cast<SetPauseModeFn>(kSetPauseMode)(gu, mode, st.pause ? 1 : 0);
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
                auto gu = *reinterpret_cast<uint8_t**>(kGameUnit);
                uint32_t mask = gu != nullptr ? ReadAt<uint32_t>(gu, kGameUnitPauseModes) : 0;
                if ((mask & ((1u << 7) | (1u << 8))) == 0 || phase != menu::kPhaseMain)
                {
                    s_menuStaleFrames = 0;
                    if ((mask & ((1u << 7) | (1u << 8))) == 0)
                        s_menuPausedByUs = false;
                    return;
                }
                if (++s_menuStaleFrames < 2)
                    return;
                for (int mode : kMenuPauseModes)
                    reinterpret_cast<SetPauseModeFn>(kSetPauseMode)(gu, mode, 0);
                s_menuPausedByUs = false;
                s_menuStaleFrames = 0;
                enhanced::Log("coop: menu: pause modes 7/8 were still on in the main phase after the menu (mask 0x%X): turned off", mask);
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
                st.pause ? (s_menuPause.GetPolicy() == menu::Policy::Always ? "paused (inventory_pause=1)" : "paused (no other player in this room)")
                         : (s_menuPause.GetPolicy() == menu::Policy::Never ? "the game runs on (inventory_pause=0)"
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
        if (st.interrupted)
        {
            auto why = s_menuPause.Latched();
            enhanced::Log("coop: menu: %s: %s (life %d, think %d/%d): paused, closing it (Esc); the %s plays once it is closed", MenuName(kind),
                why == menu::Interrupt::Death ? "our player died in it"
                : why == menu::Interrupt::Grab ? "an enemy grabbed our player"
                                               : "the other player died",
                f.hp, f.thinkState, f.thinkSub, menu::InterruptName(why));
        }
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
            enhanced::coop::SyncOnLiveMenu();
        }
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
            s_menuPause.SetPolicy(Opt().menuPause);
            Log("coop: game hooks in from an earlier session (they did nothing in between)");
            return;
        }
        s_gameHooksIn = true;
        {
            int n = 0;
            for (auto site : kDemoEndCutCallSites)
                n += PatchCallTo(site, kSetCameraCut, reinterpret_cast<void*>(&Hook_DemoEndCameraCut)) ? 1 : 0;
            int start = PatchCallTo(kRoomStartCameraCall, kRoomStartCamera, reinterpret_cast<void*>(&Hook_RoomStartCamera)) ? 1 : 0;
            Log("coop: demo end camera cut call sites hooked: %d/%zu, the room start's %d/1", n, sizeof(kDemoEndCutCallSites) / sizeof(uintptr_t),
                start);
        }
        if (Opt().character != PlayerCharacter::Keep || Opt().blockZap)
        {
            int n = 0;
            for (auto site : kSwapPlayerCallSites)
                n += PatchCallTo(site, kSwapPlayer, reinterpret_cast<void*>(&Hook_SwapPlayer)) ? 1 : 0;
            Log("coop: swapPlayer call sites hooked: %d/%zu", n, sizeof(kSwapPlayerCallSites) / sizeof(uintptr_t));
        }
        if (Opt().blockZap)
        {
            int n = 0;
            for (auto site : kRequestChangeCallSites)
                n += PatchCallTo(site, kRequestPhase, reinterpret_cast<void*>(&Hook_RequestChange)) ? 1 : 0;
            Log("coop: phase 9 (Change) call sites hooked: %d/%zu", n,
                sizeof(kRequestChangeCallSites) / sizeof(uintptr_t));
            n = 0;
            for (auto site : kSetTeamModeCallSites)
                n += PatchCallTo(site, kSetTeamMode, reinterpret_cast<void*>(&Hook_SetTeamMode)) ? 1 : 0;
            Log("coop: setTeamMode call sites hooked: %d/%zu", n, sizeof(kSetTeamModeCallSites) / sizeof(uintptr_t));
            ApplySessionPatches(true);
        }
        if (Opt().partner != PartnerMode::Ai)
        {
            auto slot = reinterpret_cast<void**>(kSubThinkSlot);
            if (reinterpret_cast<uintptr_t>(*slot) == kSubThink)
            {
                s_realSubThink = reinterpret_cast<SubThinkFn>(*slot);
                void* hook = reinterpret_cast<void*>(&Hook_SubThink);
                Log("coop: cPlayerSubThink think hook: %s", WriteMemory(slot, &hook, sizeof(hook)) ? "ok" : "failed");
            }
            else
                Log("coop: unexpected cPlayerSubThink vtable; puppet off");
            if (Opt().puppetNoDamage)
            {
                int n = 0;
                for (auto slotAddr : kDamageSlots)
                {
                    auto dslot = reinterpret_cast<void**>(slotAddr);
                    if (reinterpret_cast<uintptr_t>(*dslot) != kDamage)
                        continue;
                    void* hook = reinterpret_cast<void*>(&Hook_Damage);
                    n += WriteMemory(dslot, &hook, sizeof(hook)) ? 1 : 0;
                }
                Log("coop: player damage slots hooked: %d/4", n);
            }
        }
        if (Opt().partner == PartnerMode::Network)
        {
            // The players' push-out (player_push.h): the puppet's own push-out and put-back are off.
            bool a = PatchCallTo(kPushOutCall, kPushOut, reinterpret_cast<void*>(&Hook_PushOut));
            bool b = PatchCallTo(kShapeOverlapCall, kShapeOverlap, reinterpret_cast<void*>(&Hook_ShapeOverlap));
            Log("coop: chara push-out hook %s, put-back hook %s (player_collision=%d)", a ? "ok" : "failed", b ? "ok" : "failed",
                Opt().playerCollision ? 1 : 0);
        }
        if (Opt().partner == PartnerMode::Network && Opt().story)
        {
            auto slot = reinterpret_cast<void**>(kThinkSlot);
            if (reinterpret_cast<uintptr_t>(*slot) == kThink)
            {
                void* hook = reinterpret_cast<void*>(&Hook_ControlledThink);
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
        s_menuPause.SetPolicy(Opt().menuPause);
        InstallSyncHooks();
    }

    // Review finding 5: a session can end (the 20 s settle timeout, the game closing on the other PC)
    // with the partner puppet parked below the floor, this player's own character parked while it
    // spectated, or the puppet not solid. Without a session nothing runs ReconcilePuppet or
    // UpdateSpectatorOwnUnit again, so the first playable frame after it puts things back here.
    void HandBackAfterSession(uint8_t* players)
    {
        auto ctrl = ReadAt<uint8_t*>(players, kPlayerControlled);
        auto partner = ReadAt<uint8_t*>(players, kPlayerPartner);
        if (ctrl == nullptr)
            return;
        // A spectator's own unit, or the parked puppet: whichever is parked, next to the other one.
        uint8_t* parked = s_spectateParked != nullptr ? s_spectateParked : s_parkedByUs ? partner : nullptr;
        if (parked != nullptr && parked != ctrl && parked != partner)
            parked = nullptr; // no longer one of sPlayer's characters (deleted): nothing to show
        if (parked != nullptr)
        {
            uint8_t* other = parked == ctrl ? partner : ctrl;
            if (other != nullptr && SceneOf(other) != nullptr && (s_spectateParked != nullptr || SceneOf(parked) == SceneOf(other)))
            {
                // A spot in one of the scene's camera zones, as UpdateSpectatorOwnUnit (coop/unpark.h).
                void* scene = SceneOf(other);
                float ownPos[3] = {ReadAt<float>(parked, kUnitPos), ReadAt<float>(parked, kUnitPos + 4), ReadAt<float>(parked, kUnitPos + 8)};
                float otherPos[3] = {ReadAt<float>(other, kUnitPos), ReadAt<float>(other, kUnitPos + 4), ReadAt<float>(other, kUnitPos + 8)};
                bool parkKnown = s_spectateParked != nullptr && s_spectateParkKnown;
                auto spot = enhanced::coop::unpark::Choose(ownPos, YawOf(parked), s_spectateParkPos, parkKnown, otherPos, YawOf(other),
                                                          [scene](const float* p) { return InCameraZone(scene, p) != 0; });
                Unpark(parked, scene, spot.pos, spot.yaw, "the session ended");
            }
            else
            {
                // In another loaded room: the vanilla "stayed behind" partner, back where it was hidden.
                WriteAt<float>(parked, kUnitPos + 0, s_parkPos[0]);
                WriteAt<float>(parked, kUnitPos + 4, s_parkPos[1] + kParkDepth);
                WriteAt<float>(parked, kUnitPos + 8, s_parkPos[2]);
                reinterpret_cast<SetHideReasonFn>(kSetHideReason)(parked, kHideParked, true);
                enhanced::Log("coop: the session ended: the parked unit is shown again in its own room");
            }
        }
        s_parkedByUs = false;
        s_spectateParked = nullptr;
        s_spectateParkKnown = false;
        // The puppet is not solid while driven (DrivePuppet); the AI's partner is.
        if (partner != nullptr && (ReadAt<uint32_t>(partner, kUnitCollisionBits) & 1))
        {
            reinterpret_cast<BitsFn>(kSetSolidOn)(partner, 1);
            enhanced::Log("coop: the session ended: the partner is solid again");
        }
        if (partner != nullptr)
            ReleaseHeld(partner, "the session ended");
        s_held.Reset();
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
            CheckThinks(players, nullptr);
            if (Opt().blockZap && ReadAt<uint8_t>(players, kPlayerTeamMode) != 0)
            {
                Log("coop: team mode was follow; set to stay");
                WriteAt<uint8_t>(players, kPlayerTeamMode, 0);
            }
            if (auto local = ReadAt<uint8_t*>(players, kPlayerControlled))
                RecordTrail(local);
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
        if (GetConfig().session)
        {
            SyncOnLateFrame();
            StoryOnLateFrame();
            WatchDeletedPartner();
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

    DebugStateData& DebugState() { return BiorandDebugState; }

    bool RemoteMotionOk(const void* unit, uint16_t packed, const char* who)
    {
        constexpr size_t kUnitMotionBanks = 0xEF4; // rMotionList*[16]
        bool ok = false;
        uint32_t count = 0;
        if (unit != nullptr && game::MotionShapeOk(packed))
            Guarded([&] {
                auto list = ReadAt<const uint8_t*>(unit, kUnitMotionBanks + game::MotionBank(packed) * 4);
                auto header = list != nullptr ? ReadAt<const uint8_t*>(list, 0x68) : nullptr;
                count = header != nullptr ? ReadAt<uint16_t>(header, 6) : 0;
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
        s_menuPause.SetPolicy(Opt().menuPause);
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
        BiorandDebugState.status[0] = '\0';
    }

    bool CoopSoloSettled()
    {
        bool settled = false;
        Guarded([&] {
            auto players = Players();
            settled = players != nullptr && !s_driven && !s_parkedByUs && s_spectateParked == nullptr && !StorySpectating();
            if (!settled || players == nullptr)
                return;
            // The swap back after a spectate comes a frame after the unpark: our own character in control, unless it
            // isn't in this game at all (Billy before he joins the story: this player goes on with Rebecca).
            auto ctrl = ReadAt<uint8_t*>(players, kPlayerControlled);
            auto partner = ReadAt<uint8_t*>(players, kPlayerPartner);
            int own = Opt().character == PlayerCharacter::Billy ? 2 : Opt().character == PlayerCharacter::Rebecca ? 1 : 0;
            bool ownInGame = (ctrl != nullptr && CharacterOf(ctrl) == own) || (partner != nullptr && CharacterOf(partner) == own);
            settled = ctrl != nullptr && (own == 0 || CharacterOf(ctrl) == own || !ownInGame);
        });
        return settled;
    }

    void MenuDebugPolicy(int policy)
    {
        auto p = policy == 1 ? menu::Policy::Always : policy == 2 ? menu::Policy::Never : menu::Policy::Coop;
        s_menuPause.SetPolicy(p);
        Log("coop: menu: pause policy set to %s (bot)", p == menu::Policy::Always ? "always (inventory_pause=1)"
                                                        : p == menu::Policy::Never ? "never (inventory_pause=0)"
                                                                                   : "the co-op rule");
    }

    void PuppetWeaponReset()
    {
        s_appliedWeapon = 0xFFFFFFFF;
    }

    bool PuppetDriven()
    {
        return NetPartner() && s_driven && NetDriven();
    }

    bool PlayerUnitParked(const void* unit)
    {
        if (unit == nullptr)
            return false;
        if (unit == s_spectateParked)
            return true;
        auto players = Players();
        return s_parkedByUs && players != nullptr && ReadAt<void*>(players, kPlayerPartner) == unit;
    }

    int RemotePlayerRoom()
    {
        return NetAlive() ? s_remote.Latest().room : -1;
    }

    bool RemotePlayerSpectating()
    {
        return NetAlive() && (s_remote.Latest().flags & game::kStateSpectating) != 0;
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
            auto partner = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerPartner) : nullptr;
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
        if (!NetPartner())
            return;
        Guarded([&]
        {
            auto players = Players();
            auto partner = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerPartner) : nullptr;
            auto local = players != nullptr ? ReadAt<uint8_t*>(players, kPlayerControlled) : nullptr;
            if (partner == nullptr || local == nullptr)
                return;
            char a[16], b[16];
            FormatRoomCode(RoomOf(local), a);
            FormatRoomCode(RoomOf(partner), b);
            // Bringing the puppet into the local room from a room it stayed behind in leaves that
            // room loaded with nobody in it (vanilla never does that: the transition only tears
            // down the room it leaves, and only when the partner is not in it). Tear such rooms
            // down here, right after the transition, the way the transition does (0x61E4E5).
            auto sceneInfo = *reinterpret_cast<uint8_t**>(kSceneInfo);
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
                reinterpret_cast<AddCharaFn>(kAddChara)(sceneInfo, SceneOf(local), partner);
                s_parkPos[0] = ReadAt<float>(local, kUnitPos + 0);
                s_parkPos[1] = ReadAt<float>(local, kUnitPos + 4) - kParkDepth;
                s_parkPos[2] = ReadAt<float>(local, kUnitPos + 8);
                WriteAt<float>(partner, kUnitPos + 0, s_parkPos[0]);
                WriteAt<float>(partner, kUnitPos + 4, s_parkPos[1]);
                WriteAt<float>(partner, kUnitPos + 8, s_parkPos[2]);
                Log("coop: hidden puppet moved into %s with the local player", a);
            }
            if (sceneInfo != nullptr)
                for (int i = 0; i < 4; i++)
                {
                    auto scene = ReadAt<uint8_t*>(sceneInfo, kSceneSlots + i * 4);
                    if (scene == nullptr || (ReadAt<uint32_t>(scene, 4) & 1) == 0 ||
                        scene == ReadAt<uint8_t*>(sceneInfo, kSceneInfoCurrent) ||
                        scene == SceneOf(local) || scene == SceneOf(partner))
                        continue;
                    char code[16];
                    FormatRoomCode(ReadAt<int32_t>(scene, kSceneRoom), code);
                    Log("coop: tearing down %s (slot %d): no player is in it", code, i);
                    reinterpret_cast<TeardownSceneFn>(kTeardownScene)(sceneInfo, scene);
                }
            // The four scene slots (sSceneInfo +0x2DC70), to see which rooms stay loaded.
            char slots[4][16] = {"-", "-", "-", "-"};
            if (sceneInfo != nullptr)
                for (int i = 0; i < 4; i++)
                    if (auto scene = ReadAt<uint8_t*>(sceneInfo, kSceneSlots + i * 4))
                        FormatRoomCode(ReadAt<int32_t>(scene, kSceneRoom), slots[i]);
            Log("coop: after the door: local in %s, partner in %s%s; scenes %s %s %s %s", a, b,
                s_parkedByUs ? " (hidden)" : "", slots[0], slots[1], slots[2], slots[3]);
        });
    }

}
