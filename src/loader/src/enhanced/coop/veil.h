#pragma once

// The veil: the single-player character change's screen effect and sound around a co-op change of view (17 Dec 2026).
// A swap, the start or end of a watch, a follow across rooms and the way back play it as the single-player change does
// (cRoomPhaseChange, game/filter/uCharaChangeFilter.h): its two sound effects and the filter's start; the change itself
// waits until the filter shows its frozen frame (state 3), so the camera and character change is never seen; then,
// once the blur has run its time (blurDone) and the room is settled (no door or load, the main phase), the fade-in.
// Pure logic: the glue (coop.cpp) reads the filter and runs the steps.

#include <cstdint>

namespace enhanced::coop::veil
{
    // The single-player change's sound effects (0x60712C) and its fade-in's hold (0x607695).
    inline constexpr uint32_t kSeOut = 0xA4B;
    inline constexpr uint32_t kSeOut2 = 0xA4C;
    inline constexpr float kFadeInHold = 3.0f;

    // The filter's states (uCharaChangeFilter::State).
    inline constexpr uint32_t kFilterOff = 0;
    inline constexpr uint32_t kFilterFrozen = 3;

    // Limits: the frozen frame comes within 2 frames; without it by kOutMs the change runs anyway (unveiled). The
    // fade-in comes at the latest kBlackMaxMs after the change (a room load that never settles), and the whole veil
    // ends kInMaxMs after the fade-in even if the filter never reports off.
    inline constexpr uint32_t kOutMs = 400;
    inline constexpr uint32_t kBlackMaxMs = 6000;
    inline constexpr uint32_t kInMaxMs = 3000;

    enum class Stage : uint8_t
    {
        Idle,  // nothing
        Out,   // started: waiting for the frozen frame
        Black, // the change ran under the frozen frame: waiting for the blur's time and a settled room
        In,    // fading in
    };

    struct Frame
    {
        uint32_t nowMs = 0;
        bool filter = false;       // sRoomControl has its filter
        uint32_t filterState = 0;  // its state
        bool blurDone = false;     // uCharaChangeFilter::blurDone
        bool settled = false;      // the main phase, playable, no door or load
    };

    struct Step
    {
        bool start = false;  // play the sound effects, start the filter
        bool apply = false;  // run the pending changes now
        bool fadeIn = false; // start the fade-in
        bool done = false;   // the veil ended
        bool unveiled = false; // apply: without the frozen frame (no filter, or it didn't come in time)
        bool lost = false;   // the filter left its frozen frame on its own (a room load reset it): no fade-in
    };

    class Veil
    {
    public:
        Stage Current() const { return m_stage; }
        // The player sees the frozen frame (or it's coming): no input reaches the game.
        bool Covering() const { return m_stage == Stage::Out || m_stage == Stage::Black; }
        uint32_t StartMs() const { return m_startMs; }

        // A change wants the veil. Returns true when it must wait for the next Update's apply; false when it can run
        // right away (the frozen frame already shows; or the fade-in is on: too late to hide it, too soon to start again).
        bool Begin(uint32_t nowMs)
        {
            if (m_stage == Stage::Black)
            {
                m_changed = true;
                return false;
            }
            if (m_stage == Stage::In)
                return false;
            if (m_stage == Stage::Idle)
                Cover(nowMs);
            m_pending = true;
            return true;
        }

        // The veil before a change that may come (a swap's handshake): the frozen frame stays until Begin (the change)
        // or Cancel (none comes).
        void Cover(uint32_t nowMs)
        {
            if (m_stage != Stage::Idle)
                return;
            m_stage = Stage::Out;
            m_startMs = nowMs;
            m_started = false;
            m_changed = false;
            m_cancel = false;
        }

        // No change will come (a swap that didn't happen): fade in as soon as the frozen frame shows.
        void Cancel()
        {
            if (m_stage != Stage::Idle)
                m_cancel = true;
        }

        Step Update(const Frame& f)
        {
            Step s;
            switch (m_stage)
            {
            case Stage::Idle:
                break;
            case Stage::Out:
                if (!m_started)
                {
                    m_started = true;
                    if (f.filter)
                    {
                        s.start = true;
                        return s;
                    }
                }
                if (f.filter && f.filterState == kFilterFrozen)
                {
                    s.apply = m_pending;
                    m_changed = m_changed || m_pending;
                    m_pending = false;
                    m_stage = Stage::Black;
                    m_blackMs = f.nowMs;
                    return s;
                }
                if (!f.filter || f.nowMs - m_startMs >= kOutMs)
                {
                    // No frozen frame: the change runs anyway; no fade-in to wait for.
                    s.apply = m_pending;
                    s.unveiled = m_pending;
                    s.done = true;
                    Reset();
                }
                break;
            case Stage::Black:
                if (!f.filter || f.filterState != kFilterFrozen)
                {
                    s.lost = true;
                    s.done = true;
                    Reset();
                    break;
                }
                // A cover waits for its change (or the cancel); then the blur's time (single-player's) and a settled room.
                if ((m_cancel && f.settled) || (m_changed && f.blurDone && f.settled) || f.nowMs - m_blackMs >= kBlackMaxMs)
                {
                    s.fadeIn = true;
                    m_stage = Stage::In;
                    m_inMs = f.nowMs;
                }
                break;
            case Stage::In:
                if (!f.filter || f.filterState == kFilterOff || f.nowMs - m_inMs >= kInMaxMs)
                {
                    s.done = true;
                    Reset();
                }
                break;
            }
            return s;
        }

        void Reset()
        {
            m_stage = Stage::Idle;
            m_pending = false;
            m_changed = false;
            m_cancel = false;
            m_started = false;
        }

        // A change waits for the frozen frame (the glue runs it at once when it resets the veil).
        bool Pending() const { return m_pending; }

    private:
        Stage m_stage = Stage::Idle;
        bool m_pending = false; // a change waits for the frozen frame
        bool m_changed = false; // the change ran (under the frozen frame)
        bool m_cancel = false;  // no change comes: fade in once the frozen frame shows
        bool m_started = false; // the start step was given
        uint32_t m_startMs = 0;
        uint32_t m_blackMs = 0;
        uint32_t m_inMs = 0;
    };

    inline const char* StageText(Stage s)
    {
        switch (s)
        {
        case Stage::Idle: return "idle";
        case Stage::Out: return "out";
        case Stage::Black: return "black";
        case Stage::In: return "in";
        }
        return "?";
    }
}
