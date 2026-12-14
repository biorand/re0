// Door skip (biorand/re0#138): cuts the door animation played between rooms.
//
//   press    always on: the door plays as usual, and pressing Action (after it was seen up once since the
//            door started) cuts it short: the screen fades out as soon as the next room is loaded.
//   always   Options > Enhanced > Door skip: On (optionsmenu.cpp, config.ini [ENHANCED] DoorSkip): every door is the plain
//            fade the game uses for vents (door model 0): fade out, the next room loads, fade in. No door
//            model, no door sound.
// For tests, biorand-debug.ini door_skip=off|press|always overrides both.
//
// Every door is also logged with its timings, whatever the setting:
//   door: tr02 -> tr04:0, model 3 dir 0
//   door: done in 7516 ms (skip off): fade out 516, door arcs 93, door 5735, end 1172; changeRoom 0 ms
//
// The door transition (Jan 28 2025 build; see the Door Skip wiki page):
//  * sDoorLoad (*0xDCBEB8), vtable 0xCD3120. Its update (slot 6, 0xCD3138 = 0x552300) runs once a frame from
//    cRoomPhaseDoorLoad::update (0x607900, room phase 4), which pops the phase once +0x43 is set.
//  * sDoorLoad::start (0x552B50) sets the target (+0x20 room, +0x24 entry), the door (+0x34 model, +0x38
//    direction), +0x2C timer = 0, +0x44 state = 0, +0x48 next state = -1, clears +0x42/+0x43.
//  * The update applies +0x48 to +0x44 when it isn't -1 (and never resets it), then by state:
//      0  fade out (0.5), start loading the door arcs (0x551FA0: arc\game\d\d%02x, the model, motion, camera,
//         door\scene\d%02x%d, its light and its sound list) -> 1
//      1  the fade is done -> 2
//      2  the arcs are loaded: the door model and scene (0x5527C0), the door's motion (0x5529B0 sets the
//         timer +0x2C from the motion length), fade in (0.5) -> 4; door model 0x6F plays sound 0xB600 first -> 3
//      3  that sound is over -> door motion, fade in -> 4
//      4  the door plays. While the timer is not 0 it counts down by 2 * dt, and once 0x551CC0 (the next room's
//         files have loaded, then the partner's part) returns true the room is changed: 0x552720 -> changeRoom
//         (0x610C60), once (+0x28 = 1). In the timer's last second the screen fades out (0.3); with the room
//         loaded -> 5
//      5  waits for the timer, the fade, the door motion (0x551C70, called at 0x552629) and the door sound
//         (+0x3C, unless +0x40), then sets the new room up and finishes: +0x43 = 1, +0x48 = -1.
//  * Skipping: "always" sets the model and direction to 0 before state 0 runs. In state 4, "always" (and
//    "press" after a press) brings the timer down to a small value that is not 0 (0 would stop the countdown
//    and the room would never load), sets +0x40 so the door sound isn't waited for (state 5 stops the door
//    sounds anyway, 0x552E10), and makes the door motion count as over.
//  * Action: the game's input object for player 1 is *(sPad+0xC24) (sPad* at 0xE2D7C8); its vtable slot 0x44
//    is what a door trigger asks (cond 31, 0x566790). 0x600630, the usual way to it, hands out a dummy while
//    a door loads, so this reads the object directly.

#include "guard.h"
#include "hook.h"
#include "loader.h"
#include "log.h"

#include <cstdint>
#include <cstring>
#include <string>

namespace
{
    constexpr uintptr_t kDoorLoadUpdateSlot = 0xCD3138;   // vtable 0xCD3120, slot 6
    constexpr uintptr_t kDoorLoadUpdate = 0x552300;
    constexpr uintptr_t kDoorMotionDone = 0x551C70;       // bool __thiscall(sDoorLoad*)
    constexpr uintptr_t kDoorMotionDoneCallSite = 0x552629;
    constexpr uintptr_t kDoorChangeRoom = 0x552720;       // void __thiscall(sDoorLoad*): changeRoom(+0x20, +0x24, 0x20001)
    constexpr uintptr_t kDoorChangeRoomCallSite = 0x552548;
    constexpr uintptr_t kPad = 0xE2D7C8;                  // sPad*
    constexpr size_t kPadPlayerInput = 0xC24;             // input object of player 1
    constexpr size_t kInputActionSlot = 0x44 / 4;         // bool __thiscall(input*): Action

    // sDoorLoad fields.
    constexpr size_t kRoom = 0x20;
    constexpr size_t kEntry = 0x24;
    constexpr size_t kTimer = 0x2C;      // float
    constexpr size_t kModel = 0x34;
    constexpr size_t kDirection = 0x38;
    constexpr size_t kNoSoundWait = 0x40; // u8: state 5 doesn't wait for the door sound (+0x3C)
    constexpr size_t kDone = 0x43;
    constexpr size_t kState = 0x44;
    constexpr size_t kNextState = 0x48;

    constexpr int kStatePlay = 4;
    constexpr int kStateEnd = 5;
    constexpr int kStateCount = 6;
    // What the timer is brought down to when skipping. Not 0: state 4 only counts down (and loads the room)
    // while the timer is not 0.
    constexpr float kSkipTimer = 0.001f;

    enum class Mode
    {
        Off,
        Always,
        Press,
    };

    using UpdateFn = void(__thiscall*)(void* self);
    using BoolFn = bool(__thiscall*)(void* self);
    using VoidFn = void(__thiscall*)(void* self);

    // biorand-debug.ini door_skip=, for tests; otherwise press, or always with the setting on.
    bool s_override;
    Mode s_overrideMode = Mode::Press;
    Mode s_mode = Mode::Press; // of the door in progress
    bool s_installed;
    UpdateFn s_realUpdate;

    // The door in progress (game thread only).
    struct Door
    {
        bool active;
        bool skip;          // cut short (always, or press after a press)
        bool released;      // press: Action was seen up since the door started
        int lastState = -1; // effective state at the end of the last update
        ULONGLONG start;
        ULONGLONG stateStart[kStateCount];
        ULONGLONG stateMs[kStateCount];
        ULONGLONG changeRoomMs;
    } s_door;

    template <typename T>
    T& Field(void* self, size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<uint8_t*>(self) + offset);
    }

    int EffectiveState(void* self)
    {
        int next = Field<int>(self, kNextState);
        return next != -1 ? next : Field<int>(self, kState);
    }

    const char* ModeName(Mode mode)
    {
        switch (mode)
        {
        case Mode::Always:
            return "always";
        case Mode::Press:
            return "press";
        default:
            return "off";
        }
    }

    bool ParseMode(const std::string& value, Mode& mode)
    {
        const char* v = value.c_str();
        if (_stricmp(v, "off") == 0 || _stricmp(v, "0") == 0)
            mode = Mode::Off;
        else if (_stricmp(v, "always") == 0)
            mode = Mode::Always;
        else if (_stricmp(v, "press") == 0)
            mode = Mode::Press;
        else
            return false;
        return true;
    }

    bool ActionPressed()
    {
        return enhanced::GuardedOr(false, [] {
            auto pad = *reinterpret_cast<uint8_t**>(kPad);
            if (pad == nullptr)
                return false;
            auto input = *reinterpret_cast<void**>(pad + kPadPlayerInput);
            if (input == nullptr)
                return false;
            auto vtable = *reinterpret_cast<void***>(input);
            return reinterpret_cast<BoolFn>(vtable[kInputActionSlot])(input);
        });
    }

    Mode CurrentMode()
    {
        if (s_override)
            return s_overrideMode;
        return enhanced::DoorSkipSetting() ? Mode::Always : Mode::Press;
    }

    void BeginDoor(void* self)
    {
        s_mode = CurrentMode();
        s_door = Door{};
        s_door.active = true;
        s_door.start = GetTickCount64();
        s_door.stateStart[0] = s_door.start;

        char from[16], to[16];
        enhanced::FormatRoomCode(enhanced::CurrentRoom(), from);
        enhanced::FormatRoomCode(Field<int>(self, kRoom), to);
        enhanced::Log("door: %s -> %s:%d, model %d dir %d", from, to, Field<int>(self, kEntry), Field<int>(self, kModel),
                     Field<int>(self, kDirection));

        if (s_mode == Mode::Always)
        {
            // The vents' transition (door model 0, arc\game\d\d00, 33 KB): no door model, no door sound.
            Field<int>(self, kModel) = 0;
            Field<int>(self, kDirection) = 0;
            s_door.skip = true;
        }
    }

    void EndDoor()
    {
        ULONGLONG now = GetTickCount64();
        enhanced::Log("door: done in %llu ms (skip %s%s): fade out %llu, door arcs %llu, door %llu, end %llu; "
                     "changeRoom %llu ms",
                     now - s_door.start, ModeName(s_mode),
                     s_mode == Mode::Press ? (s_door.skip ? ", pressed" : ", not pressed") : "",
                     s_door.stateMs[0] + s_door.stateMs[1], s_door.stateMs[2] + s_door.stateMs[3],
                     s_door.stateMs[4], s_door.stateMs[5], s_door.changeRoomMs);
        s_door.active = false;
    }

    void __fastcall Hook_DoorLoadUpdate(void* self, void* /*edx*/)
    {
        int state = EffectiveState(self);
        bool done = Field<uint8_t>(self, kDone) != 0;
        if (!done && state == 0 && s_door.lastState != 0)
            BeginDoor(self);

        if (s_door.active && !done)
        {
            if (s_mode == Mode::Press && !s_door.skip)
            {
                bool pressed = ActionPressed();
                if (!pressed)
                    s_door.released = true;
                else if (s_door.released)
                {
                    s_door.skip = true;
                    enhanced::Log("door: Action pressed in state %d after %llu ms; skipping", state,
                                 GetTickCount64() - s_door.start);
                }
            }
            // State 4 counts the timer down and fades out; state 5 waits for the timer, the fade, the motion and the
            // door sound. A press can come in either, so both get the shorter timer and no wait for the sound.
            if (s_door.skip && (state == kStatePlay || state == kStateEnd))
            {
                float& timer = Field<float>(self, kTimer);
                if (timer > kSkipTimer)
                    timer = kSkipTimer;
                Field<uint8_t>(self, kNoSoundWait) = 1;
            }
        }

        s_realUpdate(self);

        int after = EffectiveState(self);
        if (s_door.active && after != state && after >= 0 && after < kStateCount)
        {
            ULONGLONG now = GetTickCount64();
            if (state >= 0 && state < kStateCount)
                s_door.stateMs[state] += now - s_door.stateStart[state];
            s_door.stateStart[after] = now;
        }
        s_door.lastState = after;
        if (s_door.active && Field<uint8_t>(self, kDone) != 0)
        {
            if (state >= 0 && state < kStateCount)
                s_door.stateMs[state] += GetTickCount64() - s_door.stateStart[state];
            EndDoor();
        }
    }

    // State 5 waits for the door's motion to end; a skipped door doesn't.
    bool __fastcall Hook_DoorMotionDone(void* self, void* /*edx*/)
    {
        if (s_door.active && s_door.skip)
            return true;
        return reinterpret_cast<BoolFn>(kDoorMotionDone)(self);
    }

    // Times changeRoom (loading the next room), which state 4 calls once.
    void __fastcall Hook_DoorChangeRoom(void* self, void* /*edx*/)
    {
        ULONGLONG t0 = GetTickCount64();
        reinterpret_cast<VoidFn>(kDoorChangeRoom)(self);
        s_door.changeRoomMs = GetTickCount64() - t0;
    }

    bool IsCall(uintptr_t site, uintptr_t expected)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        return p[0] == 0xE8 && site + 5 + rel == expected;
    }

    bool PatchCall(uintptr_t site, uintptr_t expected, void* hook)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        if (p[0] != 0xE8 || site + 5 + rel != expected)
        {
            enhanced::Log("door: unexpected code at 0x%08X; hook not installed", static_cast<unsigned>(site));
            return false;
        }
        uint8_t code[5] = {0xE8};
        int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
        std::memcpy(code + 1, &newRel, sizeof(newRel));
        return enhanced::WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code));
    }
}

namespace enhanced
{
    void InstallDoorSkip()
    {
        std::string value;
        if (DebugDoorSkip(value))
        {
            if (!ParseMode(value, s_overrideMode))
                Log("door: bad door_skip '%s' in biorand-debug.ini (off, always or press)", value.c_str());
            else
            {
                s_override = true;
                Log("door: door_skip=%s from biorand-debug.ini", ModeName(s_overrideMode));
            }
        }

        // The hooks are installed whatever the mode, for the timing log. Every site is checked before any is
        // written; the call sites go in first (without the update hook they do nothing: s_door is never active).
        auto slot = reinterpret_cast<void**>(kDoorLoadUpdateSlot);
        if (reinterpret_cast<uintptr_t>(*slot) != kDoorLoadUpdate || !IsCall(kDoorChangeRoomCallSite, kDoorChangeRoom) ||
            !IsCall(kDoorMotionDoneCallSite, kDoorMotionDone))
        {
            Log("door: unexpected code; door skip not installed");
            return;
        }
        if (!PatchCall(kDoorChangeRoomCallSite, kDoorChangeRoom, reinterpret_cast<void*>(&Hook_DoorChangeRoom)) ||
            !PatchCall(kDoorMotionDoneCallSite, kDoorMotionDone, reinterpret_cast<void*>(&Hook_DoorMotionDone)))
            return;
        s_realUpdate = reinterpret_cast<UpdateFn>(*slot);
        void* hook = reinterpret_cast<void*>(&Hook_DoorLoadUpdate);
        s_installed = WriteMemory(slot, &hook, sizeof(hook));
        Log("door: hook sDoorLoad::update: %s", s_installed ? "ok" : "failed");
    }

    bool DoorSkipInstalled()
    {
        return s_installed;
    }
}
