#pragma once

// Hold to swap characters (pure, tested by coop_game_test). 16 Dec 2026; the hold 2 s and the waiting request 17 Dec 2026.
//
// * The switch-character button (V; the pad's zap button) held for kHoldMs asks to swap characters: an indicator at the
//   top right of both screens says so. A shorter press still toggles watching the other player (spectate.h Watch) on
//   its release. The request stays after the button is let go, until the swap is done, a refusal that can't pass ends
//   it, or the player presses the button again (that cancels it; the press is not a watch toggle). Once the swap is
//   done or refused, the button must be let go before it asks again (no swap straight back while still held).
// * When both players ask the host decides: SwapGo (with the host's own refusal, if any) -> the guest checks its side
//   and answers SwapReady -> the host checks again, swaps and sends SwapCommit; the guest swaps on it. Each PC holds its
//   characters still (sGameUnit's chara line) from its Go / Ready to the commit, a round trip.
// * A refusal that passes by itself (Waits: a menu, a door, an event, a hit, a sync in flight, no answer) shows no box:
//   the requests stay and the host asks again once it can (the session feedback of 16 Dec 2026: "if the other player
//   is in a menu, the swap waits for them"). Only the refusals that last (no other player, a split's roles that keep a
//   character where it is) show a box and end the requests.
// * The swap itself: each PC's character option flips (the host stays the host), its own unit becomes the other
//   one's (sPlayer::playerChange, as the single-player zap within a room), and, apart, each PC warps into the room of
//   its new character, to the place the other PC gave in its Handover. Bags stay with their characters (their owner
//   changes), enemies stay with their rooms. In a split where one character is out of play (the Centurion's cage, the
//   basement fall: Conditions::handOver) the players trade the roles instead: nobody moves, the spectator plays the
//   character in play from where it is, and the other player spectates (the roles stay with the characters).
// * The labels: "Spectating <name>" breathes (PulseAlpha) at the top centre while this player controls no character;
//   the indicator fades in and out (Fade).

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace enhanced::coop::swap
{
    inline constexpr uint32_t kHoldMs = 2000;           // 3 s until 17 Dec 2026 (the session feedback)
    inline constexpr uint32_t kGoTimeoutMs = 3000;      // host: no SwapReady in this long: abandoned (and asked again)
    inline constexpr uint32_t kRetryMs = 500;           // host: after a refusal that waits, the next Go no sooner
    inline constexpr uint32_t kCommitTimeoutMs = 10000; // guest: no SwapCommit in this long (the link's own timeout)

    // ---- The button --------------------------------------------------------------------------------------------

    struct HoldStep
    {
        bool shortPress = false;   // let go before kHoldMs: the watch's toggle
        bool requestStart = false; // held for kHoldMs: this player asks to swap
        bool requestEnd = false;   // the request ended: pressed again (cancelled) or out of the game
    };

    class Hold
    {
    public:
        enum class Stage : uint8_t
        {
            Idle,
            Down,       // held, not yet kHoldMs
            Requesting, // held past kHoldMs
            Waiting,    // let go after kHoldMs: the request stays (until answered, or a press cancels it)
            Spent,      // the request was answered or cancelled: wait for the button to be let go
        };

        // held: the button now; allowed: a frame of a game in a live session (else a press is forgotten and a request
        // ends: the title, no session).
        HoldStep Update(bool held, bool allowed, uint32_t nowMs)
        {
            HoldStep s;
            if (!allowed)
            {
                if (m_stage == Stage::Requesting || m_stage == Stage::Waiting)
                    s.requestEnd = true;
                // Spent lasts until the button is let go, also across a frame that isn't in a game.
                if (m_stage != Stage::Spent || !held)
                    m_stage = Stage::Idle;
                return s;
            }
            if (!held)
            {
                if (m_stage == Stage::Down)
                {
                    s.shortPress = true;
                    m_stage = Stage::Idle;
                }
                else if (m_stage == Stage::Requesting)
                    m_stage = Stage::Waiting;
                else if (m_stage == Stage::Spent)
                    m_stage = Stage::Idle;
                return s;
            }
            switch (m_stage)
            {
            case Stage::Idle:
                m_stage = Stage::Down;
                m_since = nowMs;
                break;
            case Stage::Down:
                if (nowMs - m_since >= kHoldMs)
                {
                    m_stage = Stage::Requesting;
                    s.requestStart = true;
                }
                break;
            case Stage::Waiting:
                // Pressed again: the request is cancelled; this press toggles nothing.
                s.requestEnd = true;
                m_stage = Stage::Spent;
                break;
            case Stage::Requesting:
            case Stage::Spent:
                break;
            }
            return s;
        }

        // The request was answered: no new one until the button is let go. Returns whether it was requesting.
        bool Spend()
        {
            bool was = Requesting();
            if (m_stage != Stage::Idle)
                m_stage = Stage::Spent;
            return was;
        }
        void Reset() { m_stage = Stage::Idle; }

        Stage Current() const { return m_stage; }
        bool Requesting() const { return m_stage == Stage::Requesting || m_stage == Stage::Waiting; }
        uint32_t HeldMs(uint32_t nowMs) const { return m_stage == Stage::Down || m_stage == Stage::Requesting ? nowMs - m_since : 0; }

    private:
        Stage m_stage = Stage::Idle;
        uint32_t m_since = 0;
    };

    // ---- Whether this PC can swap now ----------------------------------------------------------------------------

    enum class Refusal : uint8_t
    {
        None = 0,
        NoSession = 1,       // no other player connected
        Spectating = 2,      // this player controls no character (before Billy joins, a split's waiting player)
        OtherSpectating = 3, // the other player controls none
        Event = 4,           // an event or a cutscene (this PC or the other's story barrier)
        Door = 5,            // a door, a load, a warp
        Menu = 6,            // a menu, a message, the pause menu
        Hurt = 7,            // a character is hit, grabbed or dying
        Story = 8,           // the story keeps a character where it is (a split's roles)
        Busy = 9,            // state sync in flight (a bag change, a resync)
        Released = 10,       // the other player let go first (no message)
        Timeout = 11,        // no answer
        Version = 12,        // a malformed answer
    };
    inline constexpr uint8_t kLastRefusal = 12;

    // A refusal that passes by itself: the requests stay, no box, the host asks again (Coordinator). The others last
    // (or need the players to do something else): a box, and the requests end.
    inline constexpr bool Waits(Refusal r)
    {
        switch (r)
        {
        case Refusal::Event:
        case Refusal::Door:
        case Refusal::Menu:
        case Refusal::Hurt:
        case Refusal::Busy:
        case Refusal::Timeout:
            return true;
        default:
            return false;
        }
    }

    inline const char* RefusalText(Refusal r)
    {
        switch (r)
        {
        case Refusal::NoSession: return "no other player";
        case Refusal::Spectating:
        case Refusal::OtherSpectating: return "a player is spectating";
        case Refusal::Event: return "during an event";
        case Refusal::Door: return "during a door or a load";
        case Refusal::Menu: return "while a menu is open";
        case Refusal::Hurt: return "a character is hurt or grabbed";
        case Refusal::Story: return "the story keeps the characters where they are";
        case Refusal::Busy: return "the game is syncing";
        case Refusal::Released: return "the other player let go";
        case Refusal::Timeout: return "no answer from the other player";
        case Refusal::Version: return "a bad answer";
        case Refusal::None: break;
        }
        return "-";
    }

    // What one PC sees of itself (and of the other player's states) at a swap's check.
    struct Conditions
    {
        bool connected = false;       // a live session, the other player's states coming in
        bool spectating = false;      // this player controls no character of its own (StorySpectating)
        bool otherSpectating = false; // the other player's state says it spectates
        bool event = false;           // the story barrier holds or plays an event, or a script camera
        bool mainPhase = false;       // the room's main phase, a playable frame
        bool door = false;            // a door transition or a warp is on
        bool menu = false;            // the inventory, the map, a message, the pause menu
        bool hurt = false;            // our character: think state 2 / 3, HP <= 0, held bits
        bool otherHurt = false;       // the other player's state: damage / dying
        bool otherBusy = false;       // the other player's state: not playable, frozen or in a door
        bool storyForced = false;     // a split's roles: not both characters Play
        bool handOver = false;        // ... and the split lets the roles change hands (one character Spectate, the other
                                      // Play, both units in the game: the Centurion's cage, the basement fall)
        bool syncBusy = false;        // bag proposals in flight, sync inbox not empty, a resync
    };

    inline Refusal Evaluate(const Conditions& c)
    {
        if (!c.connected)
            return Refusal::NoSession;
        // A split's spectator may swap when the split lets the roles change hands (item 18 of the session feedback:
        // a guest who joined during the Centurion's fight spectated Rebecca's cage and couldn't take over Billy).
        if (c.spectating && !c.handOver)
            return Refusal::Spectating;
        if (c.otherSpectating && !c.handOver)
            return Refusal::OtherSpectating;
        if (c.event)
            return Refusal::Event;
        if (c.storyForced && !c.handOver)
            return Refusal::Story;
        if (c.door)
            return Refusal::Door;
        if (c.menu || !c.mainPhase)
            return Refusal::Menu;
        if (c.hurt || c.otherHurt)
            return Refusal::Hurt;
        if (c.otherBusy)
            return Refusal::Door;
        if (c.syncBusy)
            return Refusal::Busy;
        return Refusal::None;
    }

    // ---- Wire format (sync message range) -----------------------------------------------------------------------

    enum class SwapMessage : uint16_t
    {
        Go = 0x196,     // host -> guest: both ask; the host's own refusal (0: it can)
        Ready = 0x197,  // guest -> host: the guest's refusal (0: held still and ready), its character's handover
        Commit = 0x198, // host -> guest: swapped on the host (refusal 0, its character's handover) or abandoned
    };
    inline constexpr bool IsSwapMessage(uint16_t type) { return type >= 0x196 && type <= 0x198; }

    // Where and how the sender's character is, for the PC that takes it over (the other PC's puppet of it lags by the
    // interpolation delay, and apart it is parked).
    //   0x00 u8  character   1 Rebecca, 2 Billy
    //   0x01 u8  (0)
    //   0x02 i16 hp
    //   0x04 i32 room        scene room (stage << 8 | room)
    //   0x08 f32 pos[3]
    //   0x14 f32 yaw
    //   0x18 u32 status      unit +0x68C4 (0x1 poison)
    //   0x1C u32 weapon      equipped weapon id
    struct Handover
    {
        uint8_t character = 0;
        int16_t hp = 0;
        int32_t room = -1;
        float pos[3] = {};
        float yaw = 0;
        uint32_t status = 0;
        uint32_t weapon = 0;
    };
    inline constexpr size_t kHandoverSize = 0x20;

    // Go:     u16 serial, u8 refusal, u8 (0)
    // Ready:  u16 serial, u8 refusal, u8 (0), Handover (refusal 0 only)
    // Commit: u16 serial, u8 refusal, u8 (0), Handover (refusal 0 only)
    struct Message
    {
        uint16_t serial = 0;
        Refusal refusal = Refusal::None;
        Handover handover; // with Ready / Commit and refusal None
    };

    namespace detail
    {
        inline void Put16(std::vector<uint8_t>& o, uint16_t v)
        {
            o.push_back(static_cast<uint8_t>(v));
            o.push_back(static_cast<uint8_t>(v >> 8));
        }
        inline void Put32(std::vector<uint8_t>& o, uint32_t v)
        {
            for (int i = 0; i < 4; i++)
                o.push_back(static_cast<uint8_t>(v >> (8 * i)));
        }
        inline void PutF(std::vector<uint8_t>& o, float f)
        {
            uint32_t v;
            std::memcpy(&v, &f, 4);
            Put32(o, v);
        }
        inline uint32_t Get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
        inline float GetF(const uint8_t* p)
        {
            uint32_t v = Get32(p);
            float f;
            std::memcpy(&f, &v, 4);
            return f;
        }
    }

    inline std::vector<uint8_t> Encode(SwapMessage type, const Message& m)
    {
        std::vector<uint8_t> o;
        detail::Put16(o, m.serial);
        o.push_back(static_cast<uint8_t>(m.refusal));
        o.push_back(0);
        if (type != SwapMessage::Go && m.refusal == Refusal::None)
        {
            const Handover& h = m.handover;
            o.push_back(h.character);
            o.push_back(0);
            detail::Put16(o, static_cast<uint16_t>(h.hp));
            detail::Put32(o, static_cast<uint32_t>(h.room));
            for (float p : h.pos)
                detail::PutF(o, p);
            detail::PutF(o, h.yaw);
            detail::Put32(o, h.status);
            detail::Put32(o, h.weapon);
        }
        return o;
    }

    inline bool Decode(SwapMessage type, const uint8_t* data, size_t size, Message& m)
    {
        if (size < 4)
            return false;
        m = Message{};
        m.serial = static_cast<uint16_t>(data[0] | (data[1] << 8));
        if (data[2] > kLastRefusal || m.serial == 0)
            return false;
        m.refusal = static_cast<Refusal>(data[2]);
        bool withHandover = type != SwapMessage::Go && m.refusal == Refusal::None;
        if (size != (withHandover ? 4 + kHandoverSize : 4))
            return false;
        if (!withHandover)
            return true;
        const uint8_t* p = data + 4;
        Handover& h = m.handover;
        h.character = p[0];
        h.hp = static_cast<int16_t>(p[2] | (p[3] << 8));
        h.room = static_cast<int32_t>(detail::Get32(p + 4));
        for (int i = 0; i < 3; i++)
            h.pos[i] = detail::GetF(p + 8 + 4 * i);
        h.yaw = detail::GetF(p + 0x14);
        h.status = detail::Get32(p + 0x18);
        h.weapon = detail::Get32(p + 0x1C);
        bool finite = std::isfinite(h.yaw);
        for (float v : h.pos)
            finite = finite && std::isfinite(v) && std::fabs(v) < 1.0e7f;
        return (h.character == 1 || h.character == 2) && h.room >= 0 && h.room < 0x10000 && finite;
    }

    // ---- The handshake ------------------------------------------------------------------------------------------

    enum class Stage : uint8_t
    {
        Idle,
        HostAsked,  // host: Go sent, holding still, waiting for Ready
        GuestReady, // guest: Ready sent, holding still, waiting for Commit
    };

    // What the glue does after a step. At most one of the sends; commit and refused may come with one.
    struct Step
    {
        bool sendGo = false;
        bool sendReady = false;
        bool sendCommit = false;
        uint16_t serial = 0;
        Refusal refusal = Refusal::None; // of the send, or the outcome
        bool commit = false;             // swap now (with `peer`, the other PC's handover)
        bool refused = false;            // the request is over without a swap: show `refusal` (unless Released) and spend
        bool waiting = false;            // a refusal that waits (Waits): no box, the requests stay, asked again later
        bool hold = false;               // this PC holds its characters still from now
        bool release = false;            // ... and lets them go now
        Handover peer;
    };

    class Coordinator
    {
    public:
        explicit Coordinator(bool host = true) : m_host(host) {}
        void SetHost(bool host)
        {
            m_host = host;
            m_stage = Stage::Idle;
        }

        Stage Current() const { return m_stage; }
        bool Holding() const { return m_stage != Stage::Idle; }

        // Every frame. localWant: this player's request (Hold::Requesting); remoteWant: the other player's state says
        // it asks; localRefusal: Evaluate() on this PC now.
        Step Frame(bool localWant, bool remoteWant, Refusal localRefusal, uint32_t nowMs)
        {
            Step s;
            if (!remoteWant)
                m_waitRemoteLetGo = false;
            if (m_stage == Stage::HostAsked && nowMs - m_sinceMs >= kGoTimeoutMs)
            {
                // The answer never came: abandoned on both for now (the guest's Commit tells it), asked again later.
                s.sendCommit = true;
                s.serial = m_serial;
                s.refusal = Refusal::Timeout;
                s.waiting = true;
                s.release = true;
                m_stage = Stage::Idle;
                m_retryAtMs = nowMs + kRetryMs;
                return s;
            }
            if (m_stage == Stage::GuestReady && nowMs - m_sinceMs >= kCommitTimeoutMs)
            {
                s.waiting = true;
                s.refusal = Refusal::Timeout;
                s.release = true;
                m_stage = Stage::Idle;
                return s;
            }
            if (!m_host || m_stage != Stage::Idle || !localWant || !remoteWant || m_waitRemoteLetGo)
                return s;
            if (static_cast<int32_t>(nowMs - m_retryAtMs) < 0)
                return s;
            if (Waits(localRefusal))
            {
                // Not now here (or the other player's state says it can't): no Go, the requests stay.
                s.waiting = true;
                s.refusal = localRefusal;
                return s;
            }
            m_serial = static_cast<uint16_t>(m_serial + 1 == 0 ? 1 : m_serial + 1);
            s.sendGo = true;
            s.serial = m_serial;
            s.refusal = localRefusal;
            if (localRefusal != Refusal::None)
            {
                // Refused here for good: both requests end (the guest shows the reason from the Go).
                s.refused = true;
                return s;
            }
            m_stage = Stage::HostAsked;
            m_sinceMs = nowMs;
            s.hold = true;
            return s;
        }

        // Guest: the host's Go. localWant / localRefusal as in Frame.
        Step OnGo(const Message& m, bool localWant, Refusal localRefusal, uint32_t nowMs)
        {
            Step s;
            if (m_host)
                return s;
            if (m.refusal != Refusal::None)
            {
                // The host can't for good: our request ends too, with its reason.
                s.refused = localWant;
                s.refusal = m.refusal;
                return s;
            }
            s.sendReady = true;
            s.serial = m.serial;
            s.refusal = !localWant ? Refusal::Released : localRefusal;
            if (s.refusal != Refusal::None)
            {
                // Released: nothing to show or spend here. A refusal that waits: the host asks again later.
                if (localWant && Waits(s.refusal))
                    s.waiting = true;
                else
                    s.refused = localWant;
                return s;
            }
            m_stage = Stage::GuestReady;
            m_serial = m.serial;
            m_sinceMs = nowMs;
            s.hold = true;
            return s;
        }

        // Host: the guest's Ready. localRefusal: Evaluate() now (this PC held still since the Go).
        Step OnReady(const Message& m, Refusal localRefusal, uint32_t nowMs = 0)
        {
            Step s;
            if (!m_host || m_stage != Stage::HostAsked || m.serial != m_serial)
                return s;
            m_stage = Stage::Idle;
            s.release = true;
            if (m.refusal == Refusal::Released)
            {
                // The guest let go before the Go came: no swap; our request stays until the other asks again.
                m_waitRemoteLetGo = true;
                s.refusal = Refusal::Released;
                return s;
            }
            if (m.refusal != Refusal::None)
            {
                s.refusal = m.refusal;
                if (Waits(m.refusal))
                {
                    s.waiting = true;
                    m_retryAtMs = nowMs + kRetryMs;
                }
                else
                    s.refused = true;
                return s;
            }
            s.sendCommit = true;
            s.serial = m_serial;
            s.refusal = localRefusal;
            if (localRefusal != Refusal::None)
            {
                if (Waits(localRefusal))
                {
                    s.waiting = true;
                    m_retryAtMs = nowMs + kRetryMs;
                }
                else
                    s.refused = true;
                return s;
            }
            s.commit = true;
            s.peer = m.handover;
            return s;
        }

        // Guest: the host's Commit.
        Step OnCommit(const Message& m)
        {
            Step s;
            if (m_host || m_stage != Stage::GuestReady || m.serial != m_serial)
                return s;
            m_stage = Stage::Idle;
            s.release = true;
            if (m.refusal != Refusal::None)
            {
                s.refusal = m.refusal;
                if (Waits(m.refusal))
                    s.waiting = true;
                else
                    s.refused = true;
                return s;
            }
            s.commit = true;
            s.peer = m.handover;
            return s;
        }

        // The session ended or changed: forget a handshake (the glue lets its characters go).
        bool Reset()
        {
            bool was = m_stage != Stage::Idle;
            m_stage = Stage::Idle;
            m_waitRemoteLetGo = false;
            m_retryAtMs = 0;
            return was;
        }

    private:
        bool m_host;
        Stage m_stage = Stage::Idle;
        uint16_t m_serial = 0;
        uint32_t m_sinceMs = 0;
        bool m_waitRemoteLetGo = false; // a Released answer: no new Go until the other player's request is seen off
        uint32_t m_retryAtMs = 0;       // after a refusal that waits: no new Go before this
    };

    // ---- The labels -----------------------------------------------------------------------------------------------

    // What decides "Spectating <name>": this player controls no character of its own.
    struct LabelInputs
    {
        bool session = false;          // a session with the other player connected
        bool storyOn = false;          // a story session (StorySync) exists
        bool storySpectating = false;  // its split roles: this player spectates
        bool flagsSpectating = false;  // the split roles the story flags give (what StartStory will read)
        bool watching = false;         // the voluntary watch (the switch-character button's short press)
    };

    // The label is wanted the whole time this player has no character. Between story sessions (a resync, the join
    // load: the story is off for ~2-4 s while connected) the split roles come from the flags, as the next story
    // session reads them; StorySpectating alone said "plays" there, and a split's spectator lost the label (16 Dec 2026).
    inline bool LabelWanted(const LabelInputs& in)
    {
        if (!in.session)
            return false;
        if (in.watching)
            return true;
        return in.storyOn ? in.storySpectating : in.flagsSpectating;
    }

    // "Spectating <name>": the alpha breathes between kPulseLow and 1 over kPulseMs (a cosine, 1 at t = 0).
    inline constexpr uint32_t kPulseMs = 2600;
    inline constexpr float kPulseLow = 0.5f;
    inline float PulseAlpha(uint32_t ms)
    {
        float phase = static_cast<float>(ms % kPulseMs) / static_cast<float>(kPulseMs);
        float c = std::cos(phase * 6.2831853f); // 1 -> -1 -> 1
        return kPulseLow + (1.0f - kPulseLow) * (0.5f + 0.5f * c);
    }

    // A fade towards on (1) or off (0): kFadeInMs up, kFadeOutMs down, from where it is.
    inline constexpr uint32_t kFadeInMs = 350;
    inline constexpr uint32_t kFadeOutMs = 700;
    class Fade
    {
    public:
        float Update(bool on, uint32_t nowMs)
        {
            uint32_t dt = m_lastMs == 0 ? 0 : nowMs - m_lastMs;
            m_lastMs = nowMs == 0 ? 1 : nowMs;
            if (dt > 250)
                dt = 250; // a stall (a load) doesn't skip the fade
            float step = on ? static_cast<float>(dt) / kFadeInMs : -static_cast<float>(dt) / kFadeOutMs;
            m_alpha += step;
            m_alpha = m_alpha < 0.0f ? 0.0f : m_alpha > 1.0f ? 1.0f : m_alpha;
            return m_alpha;
        }
        float Alpha() const { return m_alpha; }
        bool Visible() const { return m_alpha > 0.0f; }

    private:
        float m_alpha = 0.0f;
        uint32_t m_lastMs = 0;
    };

    // The other player's name as it can be drawn: printable ASCII only (the overlay's font), at most 24 characters;
    // empty when nothing printable is left (the caller shows the character's name instead).
    inline void ScreenName(const char* in, char* out, size_t outSize)
    {
        size_t n = 0;
        bool any = false;
        for (const char* p = in; p != nullptr && *p != '\0' && n + 1 < outSize && n < 24; p++)
        {
            unsigned char c = static_cast<unsigned char>(*p);
            if (c >= 0x80)
            {
                // A UTF-8 sequence: one '?' for it.
                while ((static_cast<unsigned char>(p[1]) & 0xC0) == 0x80)
                    p++;
                out[n++] = '?';
                continue;
            }
            if (c < 0x20 || c == 0x7F)
                continue;
            out[n++] = static_cast<char>(c);
            any = any || c != ' ';
        }
        while (n > 0 && out[n - 1] == ' ')
            n--;
        if (!any)
            n = 0;
        if (outSize != 0)
            out[n] = '\0';
    }
}
