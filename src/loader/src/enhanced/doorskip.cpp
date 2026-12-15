// Door skip (biorand/re0#138): cuts the door animation played between rooms.
//
//   press    always on: the door plays as usual, and pressing Action (after it was seen up once since the
//            door started) cuts it short: the screen fades out as soon as the next room is loaded.
//   always   Options > Enhanced > Door skip: On (optionsmenu.cpp, config.ini [ENHANCED] DoorSkip): every door is the plain
//            fade the game uses for vents (door model 0): fade out, the next room loads, fade in. No door
//            model, no door sound.
// For tests, enhanced-debug.ini door_skip=off|press|always overrides both.
//
// Every door is also logged with its timings, whatever the setting:
//   door: tr02 -> tr04:0, model 3 dir 0
//   door: done in 7516 ms (skip off): fade out 516, door arcs 93, door 5735, end 1172; changeRoom 0 ms
//
// The door transition is described with game::door::sDoorLoad (see also the Door Skip wiki page).
//  * Skipping: "always" sets the model and direction to 0 before state 0 runs. In state 4, "always" (and "press" after
//    a press) brings the timer down to a small value that is not 0 (0 would stop the countdown and the room would
//    never load), sets mNoSoundWait so the door sound isn't waited for (state 5 stops the door sounds anyway,
//    0x552E10), and makes the door motion count as over.
//  * The hooks: sDoorLoad's update in its vtable, and the calls to motionDone (at 0x552629, in state 5) and
//    changeRoom (at 0x552548, in state 4).
//  * Action: player 1's controls (game::pad::cPlayerPad) are read from sGamePad directly: getPlayerPad (0x600630), the
//    usual way to them, hands out a dummy while a door loads.

#include "game/door/sDoorLoad.h"
#include "game/pad/sGamePad.h"
#include "guard.h"
#include "hook.h"
#include "loader.h"
#include "log.h"

#include <cstdint>
#include <cstring>
#include <string>

namespace
{
    // Hook sites (Jan 28 2025 build).
    constexpr uintptr_t kMoveSlot = 0xCD3138;           // sDoorLoad's vtable (0xCD3120) +0x18
    constexpr uintptr_t kMove = 0x552300;               // sDoorLoad::update, what the slot holds
    constexpr uintptr_t kDoorMotionEndCallSite = 0x552629;
    constexpr uintptr_t kDoorMotionEnd = 0x551C70;           // sDoorLoad::motionDone
    constexpr uintptr_t kMoveNextAreaCallSite = 0x552548;
    constexpr uintptr_t kMoveNextArea = 0x552720;           // sDoorLoad::changeRoom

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

    // enhanced-debug.ini door_skip=, for tests; otherwise press, or always with the setting on.
    bool s_override;
    Mode s_overrideMode = Mode::Press;
    Mode s_mode = Mode::Press; // of the door in progress
    bool s_installed;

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
        ULONGLONG moveNextAreaMs;
        int room, entry, model, direction; // as it started
    } s_door;

    int EffectiveState(const game::door::sDoorLoad* self)
    {
        return self->mNextState != -1 ? self->mNextState : self->mState;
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
            auto pad = game::pad::sGamePad::mpInstance;
            if (pad == nullptr)
                return false;
            auto player = pad->mPlayers[0].mpPad;
            return player != nullptr && player->action();
        });
    }

    Mode CurrentMode()
    {
        if (s_override)
            return s_overrideMode;
        return enhanced::DoorSkipSetting() ? Mode::Always : Mode::Press;
    }

    void BeginDoor(game::door::sDoorLoad* self)
    {
        s_mode = CurrentMode();
        s_door = Door{};
        s_door.active = true;
        s_door.start = GetTickCount64();
        s_door.stateStart[0] = s_door.start;
        s_door.room = self->mRoom;
        s_door.entry = self->mEntry;
        s_door.model = self->mModel;
        s_door.direction = self->mDirection;

        char from[16], to[16];
        enhanced::FormatRoomCode(enhanced::CurrentRoom(), from);
        enhanced::FormatRoomCode(self->mRoom, to);
        enhanced::Log("door: %s -> %s:%d, model %d dir %d", from, to, self->mEntry, self->mModel, self->mDirection);

        if (s_mode == Mode::Always)
        {
            // The vents' transition (door model 0, arc\game\d\d00, 33 KB): no door model, no door sound.
            self->mModel = 0;
            self->mDirection = 0;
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
                     s_door.stateMs[4], s_door.stateMs[5], s_door.moveNextAreaMs);
        s_door.active = false;
    }

    void __fastcall Hook_DoorLoadMove(game::door::sDoorLoad* self, void* /*edx*/)
    {
        int state = EffectiveState(self);
        bool done = self->mDone != 0;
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
                if (self->mTimer > kSkipTimer)
                    self->mTimer = kSkipTimer;
                self->mNoSoundWait = 1;
            }
        }

        self->move();

        int after = EffectiveState(self);
        if (s_door.active && after != state && after >= 0 && after < kStateCount)
        {
            ULONGLONG now = GetTickCount64();
            if (state >= 0 && state < kStateCount)
                s_door.stateMs[state] += now - s_door.stateStart[state];
            s_door.stateStart[after] = now;
        }
        s_door.lastState = after;
        if (s_door.active && self->mDone != 0)
        {
            if (state >= 0 && state < kStateCount)
                s_door.stateMs[state] += GetTickCount64() - s_door.stateStart[state];
            EndDoor();
        }
    }

    // State 5 waits for the door's motion to end; a skipped door doesn't.
    bool __fastcall Hook_DoorMotionEnd(game::door::sDoorLoad* self, void* /*edx*/)
    {
        if (s_door.active && s_door.skip)
            return true;
        return self->isDoorMotionEnd();
    }

    // Times changeRoom (loading the next room), which state 4 calls once.
    void __fastcall Hook_DoorMoveNextArea(game::door::sDoorLoad* self, void* /*edx*/)
    {
        ULONGLONG t0 = GetTickCount64();
        self->moveNextArea();
        s_door.moveNextAreaMs = GetTickCount64() - t0;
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
                Log("door: bad door_skip '%s' in enhanced-debug.ini (off, always or press)", value.c_str());
            else
            {
                s_override = true;
                Log("door: door_skip=%s from enhanced-debug.ini", ModeName(s_overrideMode));
            }
        }

        // The hooks are installed whatever the mode, for the timing log. Every site is checked before any is
        // written; the call sites go in first (without the update hook they do nothing: s_door is never active).
        if (!SlotHolds(kMoveSlot, kMove) || !BranchGoesTo(kMoveNextAreaCallSite, kCallRel32, kMoveNextArea) ||
            !BranchGoesTo(kDoorMotionEndCallSite, kCallRel32, kDoorMotionEnd))
        {
            Log("door: unexpected code; door skip not installed");
            return;
        }
        if (!RedirectBranch(kMoveNextAreaCallSite, kCallRel32, kMoveNextArea, CodeAddress(&Hook_DoorMoveNextArea)) ||
            !RedirectBranch(kDoorMotionEndCallSite, kCallRel32, kDoorMotionEnd, CodeAddress(&Hook_DoorMotionEnd)))
        {
            Log("door: could not write a call site; door skip not installed");
            return;
        }
        s_installed = RedirectSlot(kMoveSlot, kMove, CodeAddress(&Hook_DoorLoadMove));
        Log("door: hook sDoorLoad::update: %s", s_installed ? "ok" : "failed");
    }

    bool DoorSkipInstalled()
    {
        return s_installed;
    }

    bool DoorInProgress(int& room, int& entry, int& model, int& direction)
    {
        if (!s_installed || !s_door.active)
            return false;
        room = s_door.room;
        entry = s_door.entry;
        model = s_door.model;
        direction = s_door.direction;
        return true;
    }

    void DoorSkipDebugMode(int mode)
    {
        if (mode < 0)
        {
            std::string value;
            s_override = DebugDoorSkip(value) && ParseMode(value, s_overrideMode);
            Log("door: test: door skip back to %s", s_override ? ModeName(s_overrideMode) : "the setting");
            return;
        }
        s_override = true;
        s_overrideMode = mode == 1 ? Mode::Always : mode == 2 ? Mode::Press : Mode::Off;
        Log("door: test: door_skip=%s from the next door on (bot CoopTest 15)", ModeName(s_overrideMode));
    }
}
