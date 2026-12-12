// Co-op spike (issue #139): in-game experiments behind biorand-coop.ini. Nothing here runs unless
// <game>\biorand-coop.ini exists, and each experiment has its own key, so co-op off (no file) and an
// empty file ([coop] only, used for several instances on one PC) behave like before.
//
// Keys (key=value, '#' / ';' comments, [sections] ignored):
//   character=billy|rebecca   the controlled character on this PC. Applied with sPlayer::swapPlayer once
//                             a room is playable, and every swapPlayer(1|2) the game makes while loading
//                             a room or a save is turned into this character.
//   zap=0                     no zapping: the change-character key and the CharChange/CharChange2 script
//                             ops do nothing, and the team mode is kept on "stay" (no follow).
//   partner=puppet            the partner's AI think (cPlayerSubThink, vtable +0x14) does not run; the
//                             partner is placed every frame by puppet_source.
//   puppet_source=offset|trail|none
//                             offset: puppet_offset=<x>,<z> from the local player, in its own frame
//                             (default 120,0); trail: the local player's position puppet_delay frames
//                             ago (default 60); none: left where it is.
//   puppet_motion=copy|index|off
//                             copy: the puppet plays the local player's packed motion (+0x4A4) from the
//                             same frame; index: the puppet keeps its own bank and plays the local
//                             motion index; off (default): motion untouched.
//   puppet_damage=0           hits on the puppet (uPlayerBase::damage, vtable +0x88) are logged and
//                             dropped, and its HP is kept at the value it had when the room became
//                             playable (enemies also subtract HP themselves during grabs).
//   state_log=<n>             logs the local player's state every n frames (0 = off).
//   flag_watch=1              a thread polls the game-state flags (sGameState +0x50) every 5 ms and logs
//                             each change with the room phase, also outside playable rooms.
//   inventory_pause=0         the inventory (cRoomPhaseSubScreen) runs with pause modes 7 and 8 off.
//                             cRoomPhaseMain turns 7 and 8 on itself before it requests the sub-screen
//                             (0x6090D6 ...) and the sub-screen's leave turns them off, so the two
//                             calls in the sub-screen's enter are turned into "off" calls.
//   background=1              keeps the game running while its window is not focused (sApp +0x20, the
//                             flag the main loop checks at 0x755D94), for two instances on one PC.
//   character_on_load=0       do not rewrite the game's own swapPlayer(1|2) calls while a room or save
//                             loads; the character is then only applied in the room (tests that swap).
//
// Game addresses (Jan 28 2025 build), see the Co-op and Executable wiki pages.

#include "../coop/coop.h"
#include "../guard.h"
#include "../hook.h"
#include "../loader.h"
#include "../log.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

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

    // Inventory pause modes: sGameUnit::setPauseMode(mode, on) calls in cRoomPhaseSubScreen enter (on);
    // its leave (0x60C5B4, 0x60C5C3) turns them off and stays as it is.
    constexpr uintptr_t kSetPauseMode = 0x652CE0;    // __thiscall(sGameUnit*, int mode, int on), ret 8
    constexpr uintptr_t kSubScreenPauseSites[] = {0x60BF30, 0x60BF3F};
    constexpr uintptr_t kGameUnit = 0xE2D434;        // sGameUnit*
    constexpr size_t kGameUnitPauseModes = 0x33D8D0; // u32 mask of enabled pause modes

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

    enum class Character
    {
        Keep,
        Rebecca,
        Billy,
    };

    enum class PuppetSource
    {
        None,
        Offset,
        Trail,
    };

    struct Config
    {
        bool present = false;
        Character character = Character::Keep;
        bool blockZap = false;
        bool puppet = false;
        PuppetSource source = PuppetSource::Offset;
        float offsetX = 120.0f;
        float offsetZ = 0.0f;
        int delay = 60;
        int stateLog = 0;
        int puppetMotion = 0; // 0 off, 1 copy, 2 index
        bool puppetNoDamage = false;
        bool inventoryNoPause = false;
        bool background = false;
        bool characterOnLoad = true;
        bool flagWatch = false;
    };

    Config s_cfg;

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

    // --- Config -------------------------------------------------------------------------------

    void Trim(char*& s)
    {
        while (*s == ' ' || *s == '\t')
            s++;
        size_t n = std::strlen(s);
        while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
            s[--n] = '\0';
    }

    void ApplyOption(const char* key, const char* value)
    {
        if (_stricmp(key, "character") == 0)
        {
            if (_stricmp(value, "billy") == 0)
                s_cfg.character = Character::Billy;
            else if (_stricmp(value, "rebecca") == 0)
                s_cfg.character = Character::Rebecca;
            else
                biorand::Log("coop: bad character '%s' (billy or rebecca)", value);
        }
        else if (_stricmp(key, "zap") == 0)
            s_cfg.blockZap = std::atoi(value) == 0;
        else if (_stricmp(key, "partner") == 0)
            s_cfg.puppet = _stricmp(value, "puppet") == 0;
        else if (_stricmp(key, "puppet_source") == 0)
        {
            if (_stricmp(value, "offset") == 0)
                s_cfg.source = PuppetSource::Offset;
            else if (_stricmp(value, "trail") == 0)
                s_cfg.source = PuppetSource::Trail;
            else
                s_cfg.source = PuppetSource::None;
        }
        else if (_stricmp(key, "puppet_offset") == 0)
        {
            char* end = nullptr;
            s_cfg.offsetX = static_cast<float>(std::strtod(value, &end));
            if (end != nullptr && *end == ',')
                s_cfg.offsetZ = static_cast<float>(std::strtod(end + 1, nullptr));
        }
        else if (_stricmp(key, "puppet_delay") == 0)
        {
            int d = std::atoi(value);
            s_cfg.delay = d < 1 ? 1 : d;
        }
        else if (_stricmp(key, "puppet_motion") == 0)
            s_cfg.puppetMotion = _stricmp(value, "copy") == 0 ? 1 : _stricmp(value, "index") == 0 ? 2 : 0;
        else if (_stricmp(key, "puppet_damage") == 0)
            s_cfg.puppetNoDamage = std::atoi(value) == 0;
        else if (_stricmp(key, "state_log") == 0)
            s_cfg.stateLog = std::atoi(value);
        else if (_stricmp(key, "inventory_pause") == 0)
            s_cfg.inventoryNoPause = std::atoi(value) == 0;
        else if (_stricmp(key, "background") == 0)
            s_cfg.background = std::atoi(value) != 0;
        else if (_stricmp(key, "flag_watch") == 0)
            s_cfg.flagWatch = std::atoi(value) != 0;
        else if (_stricmp(key, "character_on_load") == 0)
            s_cfg.characterOnLoad = std::atoi(value) != 0;
        else
            biorand::Log("coop: unknown option '%s'", key);
    }

    // --- Hooks --------------------------------------------------------------------------------

    bool PatchCallTo(uintptr_t site, uintptr_t expected, void* hook)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        if (p[0] != 0xE8 || site + 5 + rel != expected)
        {
            biorand::Log("coop: unexpected code at 0x%08X; not patched", static_cast<unsigned>(site));
            return false;
        }
        uint8_t code[5] = {0xE8};
        int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
        std::memcpy(code + 1, &newRel, sizeof(newRel));
        return biorand::WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code));
    }

    int DesiredMode()
    {
        switch (s_cfg.character)
        {
        case Character::Rebecca:
            return 1;
        case Character::Billy:
            return 2;
        default:
            return -1;
        }
    }

    void __fastcall Hook_SwapPlayer(void* players, void* /*edx*/, int mode)
    {
        uintptr_t from = COOP_RETURN_ADDRESS() - 5;
        int desired = DesiredMode();
        if (mode == 0 && s_cfg.blockZap)
        {
            biorand::Log("coop: blocked swapPlayer(0) (zap) from 0x%08X", static_cast<unsigned>(from));
            return;
        }
        if ((mode == 1 || mode == 2) && desired > 0 && mode != desired && s_cfg.characterOnLoad)
        {
            biorand::Log("coop: swapPlayer(%d) from 0x%08X -> swapPlayer(%d) (character=%s)", mode,
                         static_cast<unsigned>(from), desired, desired == 2 ? "billy" : "rebecca");
            mode = desired;
        }
        reinterpret_cast<SwapPlayerFn>(kSwapPlayer)(players, mode);
    }

    void __fastcall Hook_SetTeamMode(void* players, void* /*edx*/, uint8_t follow)
    {
        if (s_cfg.blockZap && follow != 0)
        {
            biorand::Log("coop: blocked setTeamMode(follow) from 0x%08X",
                         static_cast<unsigned>(COOP_RETURN_ADDRESS() - 5));
            follow = 0;
        }
        reinterpret_cast<SetTeamModeFn>(kSetTeamMode)(players, follow);
    }

    void __fastcall Hook_RequestChange(void* roomControl, void* /*edx*/, int phase)
    {
        if (phase == kPhaseChange && s_cfg.blockZap)
        {
            biorand::Log("coop: blocked room phase 9 (Change) from 0x%08X",
                         static_cast<unsigned>(COOP_RETURN_ADDRESS() - 5));
            return;
        }
        reinterpret_cast<RequestPhaseFn>(kRequestPhase)(roomControl, phase);
    }

    void __fastcall Hook_SubScreenPause(void* gameUnit, void* /*edx*/, int mode, int on)
    {
        if (s_cfg.inventoryNoPause && (mode == 7 || mode == 8) && on != 0)
        {
            biorand::Log("coop: inventory enter: pause mode %d turned off instead of on", mode);
            on = 0;
        }
        reinterpret_cast<SetPauseModeFn>(kSetPauseMode)(gameUnit, mode, on);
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
        switch (s_cfg.source)
        {
        case PuppetSource::Offset:
        {
            float yaw = YawOf(local);
            // Facing is (sin yaw, cos yaw); "right" is (cos yaw, -sin yaw).
            float c = std::cos(yaw), s = std::sin(yaw);
            out.x = ReadAt<float>(local, kUnitPos + 0) + s_cfg.offsetX * c + s_cfg.offsetZ * s;
            out.y = ReadAt<float>(local, kUnitPos + 4);
            out.z = ReadAt<float>(local, kUnitPos + 8) - s_cfg.offsetX * s + s_cfg.offsetZ * c;
            out.yaw = yaw;
            out.room = RoomOf(local);
            out.motion = ReadAt<uint16_t>(local, kUnitMotion);
            out.frame = ReadAt<float>(local, kUnitMotionFrame);
            return true;
        }
        case PuppetSource::Trail:
        {
            int delay = s_cfg.delay < kTrailSize ? s_cfg.delay : kTrailSize - 1;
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
        auto players = Players();
        if (s_cfg.puppet && s_cfg.puppetNoDamage && players != nullptr && ReadAt<void*>(players, kPlayerPartner) == unit)
        {
            biorand::Log("coop: puppet hit dropped: attacker %p (vtable 0x%08X) group %u index %u extra %u hp %d",
                         attacker, attacker != nullptr ? *static_cast<uint32_t*>(attacker) : 0u, group, index, extra,
                         ReadAt<int32_t>(unit, kUnitHealth));
            return 0;
        }
        return reinterpret_cast<DamageFn>(kDamage)(unit, attacker, hitPos, group, index, extra);
    }

    // The partner's think. With partner=puppet the AI does not run and the unit is placed instead.
    void __fastcall Hook_SubThink(void* think, void* /*edx*/, void* unit)
    {
        auto players = Players();
        if (!s_cfg.puppet || players == nullptr || ReadAt<void*>(players, kPlayerPartner) != unit)
        {
            s_realSubThink(think, unit);
            return;
        }
        biorand::Guarded([&]
        {
            auto players = Players();
            if (players == nullptr)
                return;
            auto local = ReadAt<uint8_t*>(players, kPlayerControlled);
            if (local == nullptr)
                return;
            if (s_cfg.puppetNoDamage)
            {
                if (s_puppetHpUnit != unit)
                {
                    s_puppetHpUnit = unit;
                    s_puppetHp = ReadAt<int32_t>(unit, kUnitHealth);
                }
                int32_t hp = ReadAt<int32_t>(unit, kUnitHealth);
                if (hp != s_puppetHp)
                {
                    biorand::Log("coop: puppet hp %d -> %d by the game; set back", s_puppetHp, hp);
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
            if (s_cfg.puppetMotion != 0 && t.motion != 0xFFFF)
            {
                uint16_t cur = ReadAt<uint16_t>(unit, kUnitMotion);
                uint16_t want = s_cfg.puppetMotion == 1 ? t.motion
                                                        : static_cast<uint16_t>((cur & 0xFF00) | (t.motion & 0xFF));
                if (want != cur)
                {
                    reinterpret_cast<SetMotionFn>(kUnitSetMotionLayer0)(unit, want, 0, 4.0f, t.frame);
                    biorand::Log("coop: puppet motion 0x%04X -> 0x%04X (local 0x%04X frame %.1f) now 0x%04X", cur, want,
                                 t.motion, t.frame, ReadAt<uint16_t>(unit, kUnitMotion));
                }
            }
            if (s_frame - s_puppetLogFrame >= 120)
            {
                s_puppetLogFrame = s_frame;
                biorand::Log("coop: puppet partner at (%.1f, %.1f, %.1f) yaw %.1f motion 0x%04X", t.x, t.y, t.z,
                             t.yaw * 57.29578f, ReadAt<uint16_t>(unit, kUnitMotion));
            }
        });
    }

    // sApp: the main loop skips frames while +0x20 is 0 and the window is not focused.
    constexpr uintptr_t kApp = 0xE2D82C;
    constexpr size_t kAppRunInBackground = 0x20;

    DWORD WINAPI BackgroundThread(LPVOID)
    {
        bool logged = false;
        for (;;)
        {
            biorand::Guarded([&]
            {
                auto app = *reinterpret_cast<uint8_t**>(kApp);
                if (app != nullptr && app[kAppRunInBackground] == 0)
                {
                    app[kAppRunInBackground] = 1;
                    if (!logged)
                    {
                        logged = true;
                        biorand::Log("coop: background=1: sApp+0x20 set, the game keeps running unfocused");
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
            bool ok = biorand::Guarded([&]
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
                biorand::Log("coop: flag_watch 0x%08X (bit 14 %s, bit 1 %s) room phase %d", flags,
                             (flags & 0x4000) ? "SET" : "clear", (flags & 0x2) ? "set" : "clear", static_cast<int>(phase));
                last = flags;
            }
            Sleep(5);
        }
    }

    // --- Per frame ----------------------------------------------------------------------------

    bool s_swapLogged;
    uint32_t s_lastGameFlags = 0xFFFFFFFF;

    // Makes the configured character the controlled one, the way CharChange2 does within one scene.
    void ApplyCharacter(uint8_t* players)
    {
        int desired = DesiredMode();
        auto ctrl = ReadAt<uint8_t*>(players, kPlayerControlled);
        auto partner = ReadAt<uint8_t*>(players, kPlayerPartner);
        if (desired < 0 || ctrl == nullptr || partner == nullptr || CharacterOf(ctrl) == desired)
            return;
        biorand::Log("coop: swapPlayer(%d): controlled %s -> %s", desired, CharacterOf(ctrl) == 2 ? "billy" : "rebecca",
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
        biorand::Log("coop: controlled is now %s (unit %p), partner %p", CharacterOf(ctrl) == 2 ? "billy" : "rebecca",
                     ctrl, partner);
    }

    void LogState(uint8_t* players)
    {
        auto gs = *reinterpret_cast<uint8_t**>(kGameState);
        uint32_t flags = gs != nullptr ? ReadAt<uint32_t>(gs, kGameStateFlags) : 0;
        if (flags != s_lastGameFlags)
        {
            biorand::Log("coop: game-state flags 0x%08X (bit 14 %s)", flags, (flags & 0x4000) ? "SET" : "clear");
            s_lastGameFlags = flags;
        }
        if (s_cfg.stateLog <= 0 || s_frame % static_cast<uint32_t>(s_cfg.stateLog) != 0)
            return;
        auto ctrl = ReadAt<uint8_t*>(players, kPlayerControlled);
        auto partner = ReadAt<uint8_t*>(players, kPlayerPartner);
        if (ctrl == nullptr)
            return;
        char room[16];
        biorand::FormatRoomCode(RoomOf(ctrl), room);
        auto gameUnit = *reinterpret_cast<uint8_t**>(kGameUnit);
        biorand::Log("coop: state f=%u pause=0x%04X %s %s pos=(%.1f,%.1f,%.1f) yaw=%.1f motion=0x%04X m+4=%.3f hp=%d team=%u"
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
}

namespace biorand::coop
{
    bool Enabled()
    {
        return s_cfg.present;
    }

    void LoadConfig(const wchar_t* path)
    {
        s_cfg.present = true;
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return;
        char text[4096];
        DWORD read = 0;
        ReadFile(f, text, sizeof(text) - 1, &read, nullptr);
        CloseHandle(f);
        text[read] = '\0';
        char* next = nullptr;
        for (char* line = strtok_s(text, "\r\n", &next); line != nullptr; line = strtok_s(nullptr, "\r\n", &next))
        {
            Trim(line);
            if (line[0] == '\0' || line[0] == '#' || line[0] == ';' || line[0] == '[')
                continue;
            char* eq = std::strchr(line, '=');
            if (eq == nullptr)
                continue;
            *eq = '\0';
            char* key = line;
            char* value = eq + 1;
            Trim(key);
            Trim(value);
            ApplyOption(key, value);
        }
        Log("coop: config character=%s zap=%d partner=%s puppet_source=%d offset=%.0f,%.0f delay=%d state_log=%d "
            "inventory_pause=%d background=%d character_on_load=%d",
            s_cfg.character == Character::Billy ? "billy" : s_cfg.character == Character::Rebecca ? "rebecca" : "keep",
            s_cfg.blockZap ? 0 : 1, s_cfg.puppet ? "puppet" : "ai", static_cast<int>(s_cfg.source), s_cfg.offsetX,
            s_cfg.offsetZ, s_cfg.delay, s_cfg.stateLog, s_cfg.inventoryNoPause ? 0 : 1, s_cfg.background ? 1 : 0,
            s_cfg.characterOnLoad ? 1 : 0);
    }

    void InstallGameHooks()
    {
        if (!s_cfg.present)
            return;
        if (s_cfg.character != Character::Keep || s_cfg.blockZap)
        {
            int n = 0;
            for (auto site : kSwapPlayerCallSites)
                n += PatchCallTo(site, kSwapPlayer, reinterpret_cast<void*>(&Hook_SwapPlayer)) ? 1 : 0;
            Log("coop: swapPlayer call sites hooked: %d/%zu", n, sizeof(kSwapPlayerCallSites) / sizeof(uintptr_t));
        }
        if (s_cfg.blockZap)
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
            for (const auto& bp : kZapPatches)
            {
                bool match = std::memcmp(reinterpret_cast<const void*>(bp.address), bp.expected, bp.size) == 0;
                bool ok = match && WriteMemory(reinterpret_cast<void*>(bp.address), bp.replacement, bp.size);
                Log("coop: patch 0x%08X (%s): %s", static_cast<unsigned>(bp.address), bp.what,
                    ok ? "ok" : match ? "write failed" : "unexpected bytes, skipped");
            }
        }
        if (s_cfg.puppet)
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
            if (s_cfg.puppetNoDamage)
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
        if (s_cfg.background)
        {
            HANDLE t = CreateThread(nullptr, 0, BackgroundThread, nullptr, 0, nullptr);
            if (t != nullptr)
                CloseHandle(t);
        }
        if (s_cfg.flagWatch)
        {
            HANDLE t = CreateThread(nullptr, 0, FlagWatchThread, nullptr, 0, nullptr);
            if (t != nullptr)
                CloseHandle(t);
        }
        if (s_cfg.inventoryNoPause)
        {
            int n = 0;
            for (auto site : kSubScreenPauseSites)
                n += PatchCallTo(site, kSetPauseMode, reinterpret_cast<void*>(&Hook_SubScreenPause)) ? 1 : 0;
            Log("coop: inventory pause call sites hooked: %d/2", n);
        }
    }

    void OnRoomPlayable()
    {
        if (!s_cfg.present)
            return;
        Guarded([&]
        {
            s_frame++;
            auto players = Players();
            if (players == nullptr)
                return;
            ApplyCharacter(players);
            if (s_cfg.blockZap && ReadAt<uint8_t>(players, kPlayerTeamMode) != 0)
            {
                Log("coop: team mode was follow; set to stay");
                WriteAt<uint8_t>(players, kPlayerTeamMode, 0);
            }
            if (auto local = ReadAt<uint8_t*>(players, kPlayerControlled))
                RecordTrail(local);
            LogState(players);
        });
    }
}
