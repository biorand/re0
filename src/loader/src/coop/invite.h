#pragma once

// Co-op through Steam invites (#176): the pure parts, no game or Steam access (tests: coop_invite_test).
//
// * The lobby: every game with the loader and Steam opens a PRIVATE Steam lobby (only invitees can join)
//   of two, so Steam's overlay offers "Invite to game". Its data names the host and the loader
//   (LobbyInfo); a guest checks it before anything connects (CheckLobby).
// * The guest (GuestJoin): a friend's invite arrives (callback 333, +connect_lobby on a cold start, or
//   the bot's CoopTest 9). The guest enters the lobby, checks it, asks first when it is in a game of
//   its own (Yes/No), then starts the network to the lobby's owner. Its answer is left in its member
//   data, so the host can tell "declined" and "a different loader" apart from a join.
// * The host (HostLobby): watches its lobby's members; the first one that says "joining" is the peer
//   the network starts for. Nothing else in the game changes until that connection is made.
// * The join freeze (JoinFreeze): the host freezes, sends JoinHold and its save record; the guest loads
//   it, freezes in its first room and answers JoinReady; the host sends JoinResume and resumes after
//   half the round trip, the guest when JoinResume arrives (sync_format.h).
// * The guest's title screen while linked (TitleRefusesChoice, AttractOff).

#include "sync_format.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace biorand::coop::invite
{
    // ---- Lobby data -------------------------------------------------------------------------------

    inline constexpr const char* kKeyMarker = "biorand_coop"; // "1": a BioRand co-op lobby (this format)
    inline constexpr const char* kKeyHost = "host";           // the host's SteamID64, decimal
    inline constexpr const char* kKeyLoader = "loader";       // the loader's version (config.cpp, "dll-xxxxxxxx")
    inline constexpr const char* kKeyProtocol = "protocol";   // net::kProtocolVersion, decimal
    inline constexpr const char* kKeyUdp = "udp";             // tests (lobby=local): the host's UDP address:port
    inline constexpr const char* kKeyName = "name";           // tests (lobby=local): the host's name
    inline constexpr const char* kMarkerValue = "1";
    // A member's own data: what it did with the invite (MemberState).
    inline constexpr const char* kKeyMemberState = "biorand_state";

    struct LobbyInfo
    {
        bool marker = false;
        uint64_t host = 0;
        std::string loader;
        uint32_t protocol = 0;
        std::string udp;
        std::string name;
    };

    inline uint64_t ParseU64(const char* s)
    {
        if (s == nullptr || *s == '\0')
            return 0;
        char* end = nullptr;
        unsigned long long n = std::strtoull(s, &end, 10);
        return end != nullptr && *end == '\0' ? static_cast<uint64_t>(n) : 0;
    }

    // get(key) -> const char* (null or "" when the key isn't set).
    template <class GetFn>
    LobbyInfo ReadLobby(GetFn get)
    {
        auto text = [&](const char* key) {
            const char* v = get(key);
            return std::string(v != nullptr ? v : "");
        };
        LobbyInfo info;
        info.marker = text(kKeyMarker) == kMarkerValue;
        info.host = ParseU64(get(kKeyHost));
        info.loader = text(kKeyLoader);
        info.protocol = static_cast<uint32_t>(ParseU64(get(kKeyProtocol)));
        info.udp = text(kKeyUdp);
        info.name = text(kKeyName);
        return info;
    }

    // The data the host's lobby carries: (key, value) pairs in the order they are set.
    inline std::vector<std::pair<std::string, std::string>> LobbyData(uint64_t host, std::string_view loader, uint32_t protocol,
                                                                      std::string_view udp = {}, std::string_view name = {})
    {
        std::vector<std::pair<std::string, std::string>> d;
        d.emplace_back(kKeyMarker, kMarkerValue);
        d.emplace_back(kKeyHost, std::to_string(host));
        d.emplace_back(kKeyLoader, std::string(loader));
        d.emplace_back(kKeyProtocol, std::to_string(protocol));
        if (!udp.empty())
            d.emplace_back(kKeyUdp, std::string(udp));
        if (!name.empty())
            d.emplace_back(kKeyName, std::string(name));
        return d;
    }

    enum class LobbyCheck
    {
        Ok,
        NotBiorand,       // no marker: not a co-op lobby of this loader (or none at all)
        LoaderMismatch,   // another loader build
        ProtocolMismatch, // same loader text but another protocol (can't happen with one build; checked anyway)
        NoHost,           // Steam: no usable host id
    };

    inline const char* LobbyCheckName(LobbyCheck c)
    {
        switch (c)
        {
        case LobbyCheck::Ok: return "ok";
        case LobbyCheck::NotBiorand: return "not a BioRand co-op lobby";
        case LobbyCheck::LoaderMismatch: return "a different loader";
        case LobbyCheck::ProtocolMismatch: return "a different co-op protocol";
        case LobbyCheck::NoHost: return "no host in the lobby data";
        }
        return "?";
    }

    // needHost: the Steam link connects to info.host (lobby=local connects to info.udp instead).
    inline LobbyCheck CheckLobby(const LobbyInfo& info, std::string_view ourLoader, uint32_t ourProtocol, bool needHost)
    {
        if (!info.marker)
            return LobbyCheck::NotBiorand;
        if (info.loader != ourLoader)
            return LobbyCheck::LoaderMismatch;
        if (info.protocol != ourProtocol)
            return LobbyCheck::ProtocolMismatch;
        if (needHost ? info.host == 0 : info.udp.empty())
            return LobbyCheck::NoHost;
        return LobbyCheck::Ok;
    }

    // ---- Command line -----------------------------------------------------------------------------

    // Steam starts a game whose player accepted a lobby invite with "+connect_lobby <lobby id64>".
    // Returns the lobby id, or 0 (the last one wins; a bad id is ignored).
    inline uint64_t ParseConnectLobby(const std::vector<std::string>& args)
    {
        uint64_t lobby = 0;
        for (size_t i = 0; i + 1 < args.size(); i++)
            if (args[i] == "+connect_lobby")
                if (uint64_t id = ParseU64(args[i + 1].c_str()); id != 0)
                    lobby = id;
        return lobby;
    }

    // ---- Names and ids in text --------------------------------------------------------------------

    // A name for the game's message box: printable ASCII only (every language's font has it), no message
    // tags ('<' '>' become '(' ')'), at most `maxLen` characters; a name with nothing left becomes `fallback`.
    inline std::string SanitizeName(std::string_view name, std::string_view fallback, size_t maxLen = 24)
    {
        std::string out;
        bool lastSpace = true;
        for (unsigned char c : name)
        {
            if (out.size() >= maxLen)
                break;
            if (c == '<')
                c = '(';
            else if (c == '>')
                c = ')';
            if (c < 0x20 || c >= 0x7F)
                continue; // control characters and UTF-8 bytes
            if (c == ' ' && lastSpace)
                continue;
            out += static_cast<char>(c);
            lastSpace = c == ' ';
        }
        while (!out.empty() && out.back() == ' ')
            out.pop_back();
        return out.empty() ? std::string(fallback) : out;
    }

    // SteamIDs never go into the log: a short tag that is stable within a run ("#3fa2").
    inline void RedactId(uint64_t id, char (&out)[8])
    {
        uint64_t h = 0xCBF29CE484222325ull;
        for (int i = 0; i < 8; i++)
        {
            h ^= (id >> (i * 8)) & 0xFF;
            h *= 0x100000001B3ull;
        }
        std::snprintf(out, sizeof(out), "#%04x", static_cast<unsigned>((h ^ (h >> 32)) & 0xFFFF));
    }

    // ---- Member state -----------------------------------------------------------------------------

    enum class MemberState : uint8_t
    {
        None,     // in the lobby, nothing decided yet (checking the data, asking)
        Joining,  // connecting: the host starts its network for this member
        Declined, // the guest said No (it stays in its own game)
        Mismatch, // the guest has another loader
        Busy,     // the guest is in another co-op game
    };

    inline const char* MemberStateText(MemberState s)
    {
        switch (s)
        {
        case MemberState::Joining: return "joining";
        case MemberState::Declined: return "declined";
        case MemberState::Mismatch: return "mismatch";
        case MemberState::Busy: return "busy";
        case MemberState::None: break;
        }
        return "";
    }

    inline MemberState ParseMemberState(std::string_view s)
    {
        if (s == "joining")
            return MemberState::Joining;
        if (s == "declined")
            return MemberState::Declined;
        if (s == "mismatch")
            return MemberState::Mismatch;
        if (s == "busy")
            return MemberState::Busy;
        return MemberState::None;
    }

    // ---- Boxes (the texts are in invite_glue.cpp) -------------------------------------------------------

    enum class Box : uint8_t
    {
        None,
        Joining,        // guest, status: "Joining game..."
        LeaveAndJoin,   // guest, Yes/No: "Leave your game and join <host>?"
        Mismatch,       // guest, OK: "Can't join <host>: a different BioRand loader"
        Full,           // guest, OK: "Can't join <host>: the game is full"
        Failed,         // guest, OK: "Couldn't connect to <host>"
        Busy,           // guest, OK: "You are already in a co-op game"
        Waiting,        // guest, status for a few seconds: "Connected to <host>. Waiting for a game."
        HostJoining,    // host, status: "<name> is joining..."
        HostDeclined,   // host, status for a few seconds: "<name> declined"
        HostMismatch,   // host, status for a few seconds: "<name> has a different loader"
        HostJoined,     // host at the title, status for a few seconds: "<name> joined. Start or load a game."
        Left,           // either, status for a few seconds: "<name> left the game"
    };

    // ---- The guest ---------------------------------------------------------------------------------

    enum class GuestStage : uint8_t
    {
        Idle,
        Entering,   // JoinLobby sent, waiting for LobbyEnter
        Asking,     // in a game of its own: the Yes/No is open (this game is frozen meanwhile)
        Connecting, // the network runs to the host; nothing else changed in the game yet
        Connected,  // the session is live
    };

    inline const char* GuestStageName(GuestStage s)
    {
        switch (s)
        {
        case GuestStage::Idle: return "idle";
        case GuestStage::Entering: return "entering the lobby";
        case GuestStage::Asking: return "asking";
        case GuestStage::Connecting: return "connecting";
        case GuestStage::Connected: return "connected";
        }
        return "?";
    }

    struct GuestContext
    {
        bool sessionConnected = false; // a co-op connection is up (this PC is in a co-op game already)
        bool explicitSession = false;  // biorand-coop.ini role= / --host / --join: invites are off
        bool inGame = false;           // in a game of its own (not the title, logos or start-up)
    };

    // What the glue does next. Several can be set at once; the glue does them in field order.
    struct GuestOut
    {
        uint64_t lobby = 0;       // the lobby all of this is about (set even when the flow just ended)
        bool enterLobby = false;  // leave our own lobby, JoinLobby(lobby)
        bool leaveLobby = false;  // LeaveLobby(lobby) (after the member state, see leaveDelayMs)
        uint32_t leaveDelayMs = 0;
        bool setMemberState = false;
        MemberState memberState = MemberState::None;
        bool freeze = false;      // freeze this game (the question)
        bool unfreeze = false;
        bool ask = false;         // open the Yes/No (Box::LeaveAndJoin)
        bool goTitle = false;     // leave our own game (to the title screen)
        bool connect = false;     // start the network to the lobby's host
        bool disconnect = false;  // stop that network (it never connected)
        Box box = Box::None;      // open this box (None: leave the box alone)
        bool closeBox = false;    // close our box
        const char* log = nullptr;
    };

    class GuestJoin
    {
    public:
        static constexpr uint64_t kEnterTimeoutMs = 20000;
        static constexpr uint64_t kAskTimeoutMs = 120000;
        static constexpr uint64_t kConnectTimeoutMs = 30000;
        static constexpr uint64_t kDuplicateMs = 5000;   // the game's handler and ours both report one request
        static constexpr uint32_t kLeaveDelayMs = 2500;  // the host reads our member state before we leave

        GuestStage Stage() const { return m_stage; }
        uint64_t Lobby() const { return m_lobby; }
        uint64_t Friend() const { return m_friend; }
        const LobbyInfo& Info() const { return m_info; }

        // A join request (callback 333, +connect_lobby, the bot). friendId may be 0 (cold start).
        GuestOut OnRequest(uint64_t lobby, uint64_t friendId, const GuestContext& ctx, uint64_t now)
        {
            GuestOut o;
            o.lobby = lobby;
            if (lobby == 0)
                return o;
            if (lobby == m_lastRequestLobby && now - m_lastRequestMs < kDuplicateMs)
            {
                o.log = "the same request again (the game's handler and ours): ignored";
                return o;
            }
            m_lastRequestLobby = lobby;
            m_lastRequestMs = now;
            if (ctx.explicitSession)
            {
                o.log = "co-op is set up by biorand-coop.ini or the command line: invites are off";
                o.box = Box::Busy;
                return o;
            }
            if (ctx.sessionConnected || m_stage == GuestStage::Asking || m_stage == GuestStage::Connecting ||
                m_stage == GuestStage::Entering)
            {
                o.log = "already joining or in a co-op game: refused";
                o.box = Box::Busy;
                return o;
            }
            m_stage = GuestStage::Entering;
            m_lobby = lobby;
            m_friend = friendId;
            m_info = {};
            m_sinceMs = now;
            o.enterLobby = true;
            o.box = Box::Joining;
            o.log = "entering the host's lobby";
            return o;
        }

        // LobbyEnter_t (or the local lobby): ok = entered (response 1), full = the lobby is full.
        GuestOut OnLobbyEntered(uint64_t lobby, bool ok, bool full, const LobbyInfo& info, std::string_view ourLoader,
                                uint32_t ourProtocol, bool needHost, const GuestContext& ctx, uint64_t now)
        {
            GuestOut o;
            o.lobby = m_lobby;
            if (m_stage != GuestStage::Entering || lobby != m_lobby)
                return o;
            if (!ok)
            {
                Reset();
                o.box = full ? Box::Full : Box::Failed;
                o.log = full ? "the lobby is full (a guest is in it already)" : "couldn't enter the lobby";
                return o;
            }
            m_info = info;
            LobbyCheck check = CheckLobby(info, ourLoader, ourProtocol, needHost);
            if (check != LobbyCheck::Ok)
            {
                o.setMemberState = true;
                o.memberState = MemberState::Mismatch;
                o.leaveLobby = true;
                o.leaveDelayMs = kLeaveDelayMs;
                o.box = check == LobbyCheck::NotBiorand ? Box::Failed : Box::Mismatch;
                o.log = LobbyCheckName(check);
                Reset();
                return o;
            }
            if (ctx.inGame)
            {
                m_stage = GuestStage::Asking;
                m_sinceMs = now;
                o.freeze = true;
                o.ask = true;
                o.box = Box::LeaveAndJoin;
                o.log = "in a game of our own: asking first";
                return o;
            }
            return Connect(now, false, "the lobby checks out: connecting");
        }

        GuestOut OnAnswer(bool yes, uint64_t now)
        {
            GuestOut o;
            o.lobby = m_lobby;
            if (m_stage != GuestStage::Asking)
                return o;
            if (yes)
                return Connect(now, true, "Yes: leaving our game for the host's");
            o.unfreeze = true;
            o.setMemberState = true;
            o.memberState = MemberState::Declined;
            o.leaveLobby = true;
            o.leaveDelayMs = kLeaveDelayMs;
            o.closeBox = true;
            o.log = "No: we keep playing; the host is told";
            Reset();
            return o;
        }

        // The network connected (the glue makes the session live).
        GuestOut OnConnected(uint64_t now)
        {
            GuestOut o;
            o.lobby = m_lobby;
            if (m_stage != GuestStage::Connecting)
                return o;
            m_stage = GuestStage::Connected;
            m_sinceMs = now;
            o.log = "connected: the session is live";
            return o;
        }

        // The live session ended for good (a new request may come). The member state is cleared.
        GuestOut OnSessionEnded()
        {
            GuestOut o;
            o.lobby = m_lobby;
            if (m_stage != GuestStage::Connected)
                return o;
            o.leaveLobby = true;
            Reset();
            return o;
        }

        GuestOut Update(uint64_t now)
        {
            GuestOut o;
            o.lobby = m_lobby;
            uint64_t age = now - m_sinceMs;
            if (m_stage == GuestStage::Entering && age > kEnterTimeoutMs)
            {
                o.leaveLobby = true;
                o.box = Box::Failed;
                o.log = "no answer from Steam for the lobby in 20 s";
                Reset();
            }
            else if (m_stage == GuestStage::Asking && age > kAskTimeoutMs)
            {
                // Nobody answered: the same as No.
                o = OnAnswer(false, now);
                o.log = "no answer in 120 s: taken as No";
            }
            else if (m_stage == GuestStage::Connecting && age > kConnectTimeoutMs)
            {
                o.disconnect = true;
                o.leaveLobby = true;
                o.setMemberState = true;
                o.memberState = MemberState::None;
                o.box = Box::Failed;
                o.log = "no connection to the host in 30 s";
                Reset();
            }
            return o;
        }

    private:
        GuestStage m_stage = GuestStage::Idle;
        uint64_t m_lobby = 0;
        uint64_t m_friend = 0;
        uint64_t m_sinceMs = 0;
        uint64_t m_lastRequestLobby = 0;
        uint64_t m_lastRequestMs = 0;
        LobbyInfo m_info;

        GuestOut Connect(uint64_t now, bool leaveGame, const char* log)
        {
            GuestOut o;
            o.lobby = m_lobby;
            m_stage = GuestStage::Connecting;
            m_sinceMs = now;
            o.unfreeze = leaveGame;
            o.goTitle = leaveGame;
            o.setMemberState = true;
            o.memberState = MemberState::Joining;
            o.connect = true;
            o.box = Box::Joining;
            o.log = log;
            return o;
        }

        void Reset()
        {
            m_stage = GuestStage::Idle;
            m_lobby = 0;
            m_friend = 0;
        }
    };

    // ---- The host ----------------------------------------------------------------------------------

    struct Member
    {
        uint64_t id = 0;
        MemberState state = MemberState::None;
    };

    struct HostOut
    {
        bool arm = false;     // start the network for `peer` (only that account may connect)
        bool disarm = false;  // stop it (never connected)
        uint64_t peer = 0;
        Box box = Box::None;  // about `peer` (its name)
        const char* log = nullptr;
    };

    class HostLobby
    {
    public:
        static constexpr uint64_t kArmTimeoutMs = 60000;

        uint64_t Armed() const { return m_armed; }

        // Every poll: the lobby's members other than us. live = the session went live (a connection
        // was made once; the network keeps running and reconnects), connected = connected now.
        HostOut OnMembers(const std::vector<Member>& members, bool live, bool connected, uint64_t now)
        {
            HostOut o;
            const Member* armed = nullptr;
            for (const auto& m : members)
                if (m.id == m_armed)
                    armed = &m;
            // Declines and mismatches are shown once per member and state.
            for (const auto& m : members)
            {
                if ((m.state == MemberState::Declined || m.state == MemberState::Mismatch || m.state == MemberState::Busy) &&
                    !(m.id == m_toldId && m.state == m_toldState))
                {
                    m_toldId = m.id;
                    m_toldState = m.state;
                    o.peer = m.id;
                    o.box = m.state == MemberState::Mismatch ? Box::HostMismatch : Box::HostDeclined;
                    o.log = m.state == MemberState::Mismatch ? "a member has a different loader" : "a member declined";
                }
            }
            if (m_armed != 0)
            {
                bool gone = armed == nullptr || (armed->state != MemberState::Joining && armed->state != MemberState::None);
                if (!connected && (gone || (!live && now - m_armedMs > kArmTimeoutMs)))
                {
                    o.disarm = true;
                    o.peer = m_armed;
                    o.log = gone ? "the joining member left before connecting" : "no connection from the joining member in 60 s";
                    m_armed = 0;
                }
                return o;
            }
            if (connected)
                return o;
            for (const auto& m : members)
                if (m.state == MemberState::Joining)
                {
                    m_armed = m.id;
                    m_armedMs = now;
                    o.arm = true;
                    o.peer = m.id;
                    o.box = Box::None;
                    o.log = "a member is joining: the network starts for it";
                    return o;
                }
            return o;
        }

        void Forget() { m_armed = 0; }

    private:
        uint64_t m_armed = 0;
        uint64_t m_armedMs = 0;
        uint64_t m_toldId = 0;
        MemberState m_toldState = MemberState::None;
    };

    // ---- The join freeze ----------------------------------------------------------------------------

    struct FreezeOut
    {
        bool freeze = false;
        bool unfreeze = false;
        bool send = false;                       // send `message` of type `type`
        sync::SyncMessage type = sync::SyncMessage::JoinReady;
        sync::JoinSignal message;
        const char* log = nullptr;
    };

    class JoinFreeze
    {
    public:
        static constexpr uint64_t kHostTimeoutMs = 90000;  // the guest's load never reported back
        static constexpr uint64_t kGuestTimeoutMs = 20000; // no JoinResume after our JoinReady
        static constexpr uint32_t kMaxDelayMs = 500;
        static constexpr uint64_t kSettleMinMs = 400;
        static constexpr uint64_t kSettleMaxMs = 3000;

        explicit JoinFreeze(sync::Player self = sync::Player::Host) : m_self(self) {}

        bool Frozen() const { return m_frozen; }
        uint32_t Serial() const { return m_serial; }
        // Guest: a JoinHold came and its record isn't loaded yet.
        bool HoldPending() const { return m_holdPending; }

        // Host: a save record goes to the guest now. Freezes and sends JoinHold (before the record).
        FreezeOut HostBegin(uint64_t now)
        {
            FreezeOut o;
            if (m_self != sync::Player::Host)
                return o;
            m_serial++;
            m_sinceMs = now;
            m_resumeAtMs = 0;
            o.freeze = !m_frozen;
            m_frozen = true;
            o.send = true;
            o.type = sync::SyncMessage::JoinHold;
            o.message.serial = m_serial;
            o.log = "frozen for the guest's join; the save record follows";
            return o;
        }

        // Host: the guest's JoinReady. Sends JoinResume; the host resumes after half the round trip plus
        // the guest's own latency for taking a message in (JoinReady.delayMs: its game takes messages in
        // once a frame, a frame after they arrive; its frames right after a load are slow).
        FreezeOut OnReady(const sync::JoinSignal& m, float rttMs, uint64_t now)
        {
            FreezeOut o;
            if (m_self != sync::Player::Host || !m_frozen || m.serial != m_serial || m_resumeAtMs != 0)
            {
                o.log = "a stale JoinReady: ignored";
                return o;
            }
            uint32_t delay = (rttMs > 0 ? static_cast<uint32_t>(rttMs / 2) : 0) + m.delayMs;
            if (delay > kMaxDelayMs)
                delay = kMaxDelayMs;
            m_resumeAtMs = now + delay;
            o.send = true;
            o.type = sync::SyncMessage::JoinResume;
            o.message.serial = m_serial;
            o.message.delayMs = static_cast<uint16_t>(delay);
            o.log = "the guest is ready: resume sent";
            if (delay == 0)
            {
                o.unfreeze = true;
                m_frozen = false;
                m_resumeAtMs = 0;
            }
            return o;
        }

        // Guest: the host's JoinHold (its record follows).
        FreezeOut OnHold(const sync::JoinSignal& m)
        {
            FreezeOut o;
            if (m_self != sync::Player::Guest)
                return o;
            m_serial = m.serial;
            m_holdPending = true;
            o.log = "the host froze for our join; its save record follows";
            return o;
        }

        // Guest: the host's record is loaded and this is its first playable frame. Freezes when the host
        // holds for it (a record without a JoinHold doesn't wait); JoinReady follows once its frames have
        // settled (GuestSettled): the first frames after a load stall (190 ms seen), and a resume taken
        // in during such a stall comes late.
        FreezeOut GuestLoaded(uint64_t now)
        {
            FreezeOut o;
            if (m_self != sync::Player::Guest || !m_holdPending)
                return o;
            m_holdPending = false;
            m_readySent = false;
            m_sinceMs = now;
            o.freeze = !m_frozen;
            m_frozen = true;
            o.log = "the host's game is loaded: frozen until our frames settle";
            return o;
        }

        // Guest, every frame while frozen: sends JoinReady once `steady` (the last frames were short) and
        // at least kSettleMinMs passed, or after kSettleMaxMs anyway. takeInMs: how long a message takes
        // to reach this game's logic (about half of one of its frames).
        FreezeOut GuestSettled(uint64_t now, bool steady, uint32_t takeInMs)
        {
            FreezeOut o;
            if (m_self != sync::Player::Guest || !m_frozen || m_readySent)
                return o;
            uint64_t age = now - m_sinceMs;
            if (!(age >= kSettleMaxMs || (steady && age >= kSettleMinMs)))
                return o;
            m_readySent = true;
            m_sinceMs = now;
            o.send = true;
            o.type = sync::SyncMessage::JoinReady;
            o.message.serial = m_serial;
            o.message.delayMs = static_cast<uint16_t>(takeInMs > kMaxDelayMs ? kMaxDelayMs : takeInMs);
            o.log = steady ? "our frames settled: ready sent" : "our frames didn't settle in 3 s: ready sent anyway";
            return o;
        }

        // Guest: the host's JoinResume.
        FreezeOut OnResume(const sync::JoinSignal& m)
        {
            FreezeOut o;
            if (m_self != sync::Player::Guest || !m_frozen || m.serial != m_serial)
            {
                o.log = "a stale JoinResume: ignored";
                return o;
            }
            m_frozen = false;
            o.unfreeze = true;
            o.log = "resumed with the host";
            return o;
        }

        // Every frame: the host's delayed resume, and both timeouts.
        FreezeOut Update(uint64_t now)
        {
            FreezeOut o;
            if (!m_frozen)
                return o;
            if (m_self == sync::Player::Host && m_resumeAtMs != 0 && now >= m_resumeAtMs)
            {
                m_frozen = false;
                m_resumeAtMs = 0;
                o.unfreeze = true;
                o.log = "resumed with the guest";
            }
            else if ((m_self == sync::Player::Host || m_readySent) &&
                     now - m_sinceMs > (m_self == sync::Player::Host ? kHostTimeoutMs : kGuestTimeoutMs))
            {
                m_frozen = false;
                m_resumeAtMs = 0;
                m_holdPending = false;
                o.unfreeze = true;
                o.log = m_self == sync::Player::Host ? "the guest never reported its load in 90 s: resuming alone"
                                                     : "no resume from the host in 20 s: resuming";
            }
            return o;
        }

        // The connection dropped: never stay frozen.
        FreezeOut OnDisconnected()
        {
            FreezeOut o;
            m_holdPending = false;
            m_resumeAtMs = 0;
            if (m_frozen)
            {
                m_frozen = false;
                o.unfreeze = true;
                o.log = "disconnected while frozen: resuming";
            }
            return o;
        }

    private:
        sync::Player m_self;
        bool m_frozen = false;
        bool m_holdPending = false;
        bool m_readySent = false;
        uint32_t m_serial = 0;
        uint64_t m_sinceMs = 0;
        uint64_t m_resumeAtMs = 0;
    };

    // ---- The guest's title screen while linked ------------------------------------------------------

    inline constexpr int32_t kTitlePressAnyKey = 0x07;
    inline constexpr int32_t kTitleMainMenu = 0x20;
    inline constexpr int32_t kTitleNewGame = 0x21;
    inline constexpr int32_t kTitleLoadGame = 0x23;

    // The main menu just picked New Game or Load Game on a linked guest: put it back (the guest follows
    // the host's game instead).
    inline bool TitleRefusesChoice(int32_t before, int32_t after, bool guestLinked)
    {
        return guestLinked && before == kTitleMainMenu && (after == kTitleNewGame || after == kTitleLoadGame);
    }

    // The attract demo starts when the idle timer of "Press any key" runs out: its own pause bit stops it
    // while linked.
    inline bool AttractOff(int32_t state, bool guestLinked) { return guestLinked && state == kTitlePressAnyKey; }
}
