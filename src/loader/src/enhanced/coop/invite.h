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

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace enhanced::coop::invite
{
    // ---- Lobby data -------------------------------------------------------------------------------

    inline constexpr const char* kKeyMarker = "enhanced_coop"; // "1": an Enhanced co-op lobby (this format)
    inline constexpr const char* kKeyHost = "host";           // the host's SteamID64, decimal
    inline constexpr const char* kKeyLoader = "loader";       // the loader's version (config.cpp, "dll-xxxxxxxx")
    inline constexpr const char* kKeyProtocol = "protocol";   // net::kProtocolVersion, decimal
    inline constexpr const char* kKeyUdp = "udp";             // tests (lobby=local): the host's UDP address:port
    inline constexpr const char* kKeyName = "name";           // tests (lobby=local): the host's name
    inline constexpr const char* kMarkerValue = "1";
    // A member's own data: what it did with the invite (MemberState).
    inline constexpr const char* kKeyMemberState = "enhanced_state";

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
        NotEnhanced,      // no marker: not a co-op lobby of this loader (or none at all)
        LoaderMismatch,   // another loader build
        ProtocolMismatch, // same loader text but another protocol (can't happen with one build; checked anyway)
        NoHost,           // Steam: no usable host id
    };

    inline const char* LobbyCheckName(LobbyCheck c)
    {
        switch (c)
        {
        case LobbyCheck::Ok: return "ok";
        case LobbyCheck::NotEnhanced: return "not an Enhanced co-op lobby";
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
            return LobbyCheck::NotEnhanced;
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

    // ---- The friends list's "Invite to Play" (rich presence connect_private) ------------------------
    //
    // Steam's friends list (steamui sp.js, the friend's context menu) offers a game invite when the
    // inviter's persona has a game lobby (not set for a private lobby), a `connect` rich presence (which
    // also gives EVERY friend "Join Game": never set), or a `connect_private` rich presence: "Invite to
    // Play" -> InviteUserToGame(friend, that string). connect_private shows nothing to other friends, so
    // only an invited friend gets the string: on the command line when Steam starts their game, else in
    // GameRichPresenceJoinRequested_t (337).

    inline constexpr const char* kPresenceConnectPrivate = "connect_private";
    inline constexpr size_t kPresenceMaxValue = 256; // SDK 1.29: k_cchMaxRichPresenceValueLength, with the NUL

    // The string for our lobby: the same as Steam's own lobby invites, so a cold start goes through
    // ParseConnectLobby.
    inline std::string BuildPrivateConnect(uint64_t lobby)
    {
        return lobby != 0 ? "+connect_lobby " + std::to_string(lobby) : std::string();
    }

    // A connect string (callback 337) split at spaces and tabs, as Steam adds it to a command line.
    inline std::vector<std::string> SplitConnectString(std::string_view s)
    {
        std::vector<std::string> out;
        std::string cur;
        for (char c : s)
        {
            if (c == '\0')
                break;
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            {
                if (!cur.empty())
                    out.push_back(std::move(cur));
                cur.clear();
            }
            else
                cur += c;
        }
        if (!cur.empty())
            out.push_back(std::move(cur));
        return out;
    }

    inline uint64_t ParseConnectString(std::string_view s) { return ParseConnectLobby(SplitConnectString(s)); }

    // A private lobby lets in only players Steam has a lobby invite for, and "Invite to Play" sends none.
    // So a guest that can't enter knocks: its own rich presence enhanced_knock = the lobby id (rich
    // presence reaches friends in the same game). The host, while a friend can join, asks its player
    // about each friend whose knock names its lobby (KnockGate: "<name> wants to join your game. Allow?");
    // Yes gives that friend a lobby invite (InviteUserToLobby), and the guest's next try gets in.
    // Only someone who has our lobby id (from our connect_private) can knock, and only a friend is asked.
    inline constexpr const char* kPresenceKnock = "enhanced_knock";

    inline std::string BuildKnock(uint64_t lobby) { return lobby != 0 ? std::to_string(lobby) : std::string(); }
    inline bool KnockMatches(const char* value, uint64_t ownLobby)
    {
        return ownLobby != 0 && value != nullptr && ParseU64(value) == ownLobby;
    }

    // FriendGameInfo_t's CGameID (GetFriendGamePlayed): a plain Steam app (type 0) with this app id.
    // The host reads a friend's rich presence only when this holds (rich presence reaches only friends
    // in the same game anyway), so the knock scan costs one cached lookup per friend.
    inline bool PlaysApp(uint64_t gameId, uint32_t appId)
    {
        return (gameId & 0xFFFFFF) == appId && ((gameId >> 24) & 0xFF) == 0;
    }

    // The host's question about a knock (review finding 8). One friend is asked at a time; the others
    // keep knocking (once a second) and are asked after. Yes: that friend gets the lobby invite (again
    // at most every kAdmitMs while it is still knocking). No: its knock is ignored for kIgnoreMs. A
    // question nobody answers within kAskMs (the guest stops knocking after 30 s), or that something
    // else closed, is dropped and asked again on a later knock after kRetryMs.
    class KnockGate
    {
    public:
        static constexpr uint64_t kAskMs = 30000;
        static constexpr uint64_t kIgnoreMs = 120000;
        static constexpr uint64_t kRetryMs = 5000;
        static constexpr uint64_t kAdmitMs = 10000;
        static constexpr size_t kMaxRemembered = 64; // friends with a recent answer (bounded: oldest dropped)

        enum class Answer : uint8_t { Yes, No, Closed };

        struct Out
        {
            uint64_t ask = 0;      // open the Yes/No about this friend
            uint64_t admit = 0;    // send this friend the lobby invite
            bool closeBox = false; // the question timed out: close it
            const char* log = nullptr;
        };

        uint64_t Asking() const { return m_asking; }

        // A friend whose knock names our lobby. canAsk: a Yes/No can open now (no other box, nothing
        // else asked); otherwise the knock waits for its next round.
        Out OnKnock(uint64_t id, bool canAsk, uint64_t now)
        {
            Out o;
            if (id == 0 || id == m_asking)
                return o;
            if (const Entry* e = Find(id))
            {
                if (e->admitted && now - e->atMs < kAdmitMs)
                    return o; // invited: its next try gets in
                if (e->admitted)
                {
                    Remember(id, true, now);
                    o.admit = id;
                    o.log = "a friend we let in still knocks: lobby invite again";
                    return o;
                }
                if (now - e->atMs < e->waitMs)
                    return o; // said No (or the question went): not asked again yet
            }
            if (m_asking != 0 || !canAsk)
                return o;
            m_asking = id;
            m_askedMs = now;
            o.ask = id;
            o.log = "a friend knocked on our lobby: asking whether to let them in";
            return o;
        }

        Out OnAnswer(Answer a, uint64_t now)
        {
            Out o;
            if (m_asking == 0)
                return o;
            uint64_t id = m_asking;
            m_asking = 0;
            switch (a)
            {
            case Answer::Yes:
                Remember(id, true, now);
                o.admit = id;
                o.log = "Yes: the friend who knocked gets a lobby invite";
                break;
            case Answer::No:
                Remember(id, false, now, kIgnoreMs);
                o.log = "No: that friend's knock is ignored for 2 minutes";
                break;
            case Answer::Closed:
                Remember(id, false, now, kRetryMs);
                o.log = "the question was closed by something else: asked again on a later knock";
                break;
            }
            return o;
        }

        // Every frame.
        Out Update(uint64_t now)
        {
            Out o;
            if (m_asking != 0 && now - m_askedMs >= kAskMs)
            {
                Remember(m_asking, false, now, kRetryMs);
                m_asking = 0;
                o.closeBox = true;
                o.log = "no answer in 30 s (the friend stopped knocking): question closed";
            }
            return o;
        }

        // The lobby changed hands (a session went live, this game joins someone else's): forget all.
        void Reset()
        {
            m_asking = 0;
            m_entries.clear();
        }

        size_t RememberedCount() const { return m_entries.size(); }

    private:
        struct Entry
        {
            uint64_t id = 0;
            bool admitted = false;
            uint64_t atMs = 0;
            uint64_t waitMs = 0;
        };

        const Entry* Find(uint64_t id) const
        {
            for (const Entry& e : m_entries)
                if (e.id == id)
                    return &e;
            return nullptr;
        }

        void Remember(uint64_t id, bool admitted, uint64_t now, uint64_t waitMs = 0)
        {
            for (Entry& e : m_entries)
                if (e.id == id)
                {
                    e = {id, admitted, now, waitMs};
                    return;
                }
            if (m_entries.size() >= kMaxRemembered)
                m_entries.erase(m_entries.begin());
            m_entries.push_back({id, admitted, now, waitMs});
        }

        uint64_t m_asking = 0;
        uint64_t m_askedMs = 0;
        std::vector<Entry> m_entries;
    };

    // connect_private is set only while a friend can join this game's lobby: it is open, nobody is
    // connected or connecting, and this game isn't joining (or the guest of) someone else's.
    inline bool WantPrivateConnect(uint64_t ownLobby, bool sessionBusy, bool joining, bool guest)
    {
        return ownLobby != 0 && !sessionBusy && !joining && !guest;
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
        Mismatch,       // guest, OK: "Can't join <host>: a different Enhanced version"
        Full,           // guest, OK: "Can't join <host>: the game is full"
        Failed,         // guest, OK: "Couldn't connect to <host>"
        Busy,           // guest, OK: "You are already in a co-op game"
        Waiting,        // guest, status for a few seconds: "Connected to <host>. Waiting for a game."
        HostJoining,    // host, status: "<name> is joining..."
        HostDeclined,   // host, status for a few seconds: "<name> declined"
        HostMismatch,   // host, status for a few seconds: "<name> has a different loader"
        HostJoined,     // host at the title, status for a few seconds: "<name> joined. Start or load a game."
        HostKnock,      // host, Yes/No: "<name> wants to join your game. Allow?" (a knock, KnockGate)
        Left,           // either, status for a few seconds: "<name> left the game"
        Invite,         // the invite dialog's key: a status box for a few seconds, its text in `name` (InviteDialogText)
        Note,           // a status box for a few seconds, its text in `name` (InviteShowNote: "Rebecca is in another room.")
    };

    // A box of ours keeps the host from asking about a knock while it is up. A status box closes by itself
    // when its seconds run out and stays recorded: past its first second (the game may not show it as open
    // yet) only a box still open counts (seen in game: the "left" box kept every later knock unasked).
    inline bool BoxBlocks(bool recorded, uint64_t sinceOpenMs, bool stillOpen) { return recorded && (sinceOpenMs < 1000 || stillOpen); }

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
        bool explicitSession = false;  // --host / --join on the command line: invites are off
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

    // The result of entering a lobby (LobbyEnter_t or the local lobby).
    enum class EnterResponse : uint8_t
    {
        Ok,
        Full,
        NotAllowed, // anything else: a private lobby without an invite answers 3 (not allowed)
    };

    class GuestJoin
    {
    public:
        static constexpr uint64_t kEnterTimeoutMs = 20000;
        static constexpr uint64_t kAskTimeoutMs = 120000;
        static constexpr uint64_t kConnectTimeoutMs = 30000;
        static constexpr uint64_t kDuplicateMs = 5000;   // the game's handler and ours both report one request
        static constexpr uint32_t kLeaveDelayMs = 2500;  // the host reads our member state before we leave
        static constexpr uint64_t kKnockMs = 30000;      // knocking: how long the host has to let us in
        static constexpr uint64_t kKnockRetryMs = 2000;  // knocking: the next JoinLobby

        GuestStage Stage() const { return m_stage; }
        uint64_t Lobby() const { return m_lobby; }
        uint64_t Friend() const { return m_friend; }
        const LobbyInfo& Info() const { return m_info; }
        // Knocking on m_lobby (our rich presence enhanced_knock names it while this is true).
        bool Knocking() const { return m_stage == GuestStage::Entering && m_knockSinceMs != 0; }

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
                o.log = "co-op is set up by the command line (--host / --join): invites are off";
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
            m_knockSinceMs = 0;
            m_retryAtMs = 0;
            o.enterLobby = true;
            o.box = Box::Joining;
            o.log = "entering the host's lobby";
            return o;
        }

        // LobbyEnter_t (or the local lobby). canKnock: the lobby kind has knocking (Steam, or a local
        // test lobby that is invite-only).
        GuestOut OnLobbyEntered(uint64_t lobby, EnterResponse response, bool canKnock, const LobbyInfo& info, std::string_view ourLoader,
                                uint32_t ourProtocol, bool needHost, const GuestContext& ctx, uint64_t now)
        {
            GuestOut o;
            o.lobby = m_lobby;
            if (m_stage != GuestStage::Entering || lobby != m_lobby || m_retryAtMs != 0)
                return o;
            if (response == EnterResponse::NotAllowed && canKnock && (m_knockSinceMs == 0 || now - m_knockSinceMs < kKnockMs))
            {
                bool first = m_knockSinceMs == 0;
                if (first)
                    m_knockSinceMs = now;
                m_retryAtMs = now + kKnockRetryMs;
                o.log = first ? "not let in (a private lobby needs a lobby invite): knocking, the host invites us to its lobby"
                              : "not let in yet: trying again";
                return o;
            }
            if (response != EnterResponse::Ok)
            {
                bool full = response == EnterResponse::Full;
                bool knocked = m_knockSinceMs != 0;
                Reset();
                o.box = full ? Box::Full : Box::Failed;
                o.log = full ? "the lobby is full (a guest is in it already)"
                        : knocked ? "the host didn't let us in within 30 s (no lobby invite came)"
                                  : "couldn't enter the lobby";
                return o;
            }
            if (m_knockSinceMs != 0)
                m_knockSinceMs = 0; // in: the knock goes
            m_info = info;
            LobbyCheck check = CheckLobby(info, ourLoader, ourProtocol, needHost);
            if (check != LobbyCheck::Ok)
            {
                o.setMemberState = true;
                o.memberState = MemberState::Mismatch;
                o.leaveLobby = true;
                o.leaveDelayMs = kLeaveDelayMs;
                o.box = check == LobbyCheck::NotEnhanced ? Box::Failed : Box::Mismatch;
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
            if (m_stage == GuestStage::Entering && m_retryAtMs != 0)
            {
                if (now >= m_retryAtMs)
                {
                    m_retryAtMs = 0;
                    m_sinceMs = now;
                    o.enterLobby = true;
                }
            }
            else if (m_stage == GuestStage::Entering && age > kEnterTimeoutMs)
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
        uint64_t m_knockSinceMs = 0; // the first "not allowed" (0: not knocking)
        uint64_t m_retryAtMs = 0;    // knocking: the next JoinLobby (0: none waiting)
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
            m_knockSinceMs = 0;
            m_retryAtMs = 0;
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
            // The guest of a session that ended is still listed until its leave reaches the lobby: not again.
            if (m_ended != 0 && std::none_of(members.begin(), members.end(), [&](const Member& m) { return m.id == m_ended; }))
                m_ended = 0;
            for (const auto& m : members)
                if (m.state == MemberState::Joining && m.id != m_ended)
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

        // M19: the live session with `peer` ended (it left, timed out): a new member may join; `peer` itself
        // only once it has left the lobby and entered it again.
        void OnSessionEnded(uint64_t peer)
        {
            m_armed = 0;
            m_ended = peer;
        }

    private:
        uint64_t m_ended = 0;
        uint64_t m_armed = 0;
        uint64_t m_armedMs = 0;
        uint64_t m_toldId = 0;
        MemberState m_toldState = MemberState::None;
    };

    // ---- The end of a live session (M19) ---------------------------------------------------------------

    // How the connection of a live session went down (transport.h).
    enum class DropKind : uint8_t
    {
        None,     // connected
        Left,     // the other player left on purpose (its game closed or its session ended): endpoint.h kDisconnectLeaving
        TimedOut, // nothing from it for the timeout (10 s): its game crashed or the network is gone
        Other,    // a reset (an inbox overflow, a protocol error): both games reconnect on their own
        WeLeft,   // this player left on purpose (the guest's Quit Game, LeaveSessionAfterQuit): the network is stopped
    };

    struct SessionEndOut
    {
        bool stopNetwork = false; // net::Stop(): no reconnecting from here on (the drop is final)
        bool showLeft = false;    // the "<name> left the game." box
        bool end = false;         // the session is over: back to no session (single-player, our own lobby)
        const char* log = nullptr;
    };

    // A live invite session ends when its connection is gone for good: at once when the other player left or
    // timed out, after kReconnectGraceMs when it only dropped (a reset reconnects within ~2.3 s: the 2 s linger
    // and a Hello). The network stops then; the session ends once this PC's co-op code has handed the
    // characters back (`settled`: the partner is the AI again, a spectator has its own character) or after
    // kSettleMaxMs (an event that runs on and on).
    class SessionEnd
    {
    public:
        static constexpr uint64_t kReconnectGraceMs = 5000;
        static constexpr uint64_t kSettleMaxMs = 20000;
        static constexpr int kSettledFrames = 3; // late frames in a row with `settled`

        enum class Stage : uint8_t
        {
            Idle,     // no live session, or connected
            Grace,    // dropped: waiting for a reconnect
            Settling, // the network is stopped; waiting for the characters
        };

        Stage GetStage() const { return m_stage; }
        DropKind Why() const { return m_why; }

        // Every late frame. live = a live invite session (RuntimeSessionState 2).
        SessionEndOut Update(uint64_t now, bool live, DropKind drop, bool settled)
        {
            SessionEndOut o;
            if (!live)
            {
                m_stage = Stage::Idle;
                return o;
            }
            switch (m_stage)
            {
            case Stage::Idle:
                if (drop == DropKind::None)
                    break;
                m_sinceMs = now;
                m_why = drop;
                if (drop == DropKind::Other)
                {
                    m_stage = Stage::Grace;
                    o.log = "the connection dropped: waiting up to 5 s for it to come back";
                    break;
                }
                Stop(o, now);
                break;
            case Stage::Grace:
                if (drop == DropKind::None)
                {
                    m_stage = Stage::Idle;
                    o.log = "the connection is back: the session goes on";
                }
                else if (drop != DropKind::Other || now - m_sinceMs >= kReconnectGraceMs)
                {
                    if (drop != DropKind::Other)
                        m_why = drop;
                    Stop(o, now);
                }
                break;
            case Stage::Settling:
                m_settled = settled ? m_settled + 1 : 0;
                if (m_settled >= kSettledFrames || now - m_sinceMs >= kSettleMaxMs)
                {
                    o.end = true;
                    o.log = m_settled >= kSettledFrames ? "the characters are handed back: the session ends"
                                                        : "the characters weren't handed back within 20 s: the session ends anyway";
                    m_stage = Stage::Idle;
                }
                break;
            }
            return o;
        }

        static const char* WhyText(DropKind d)
        {
            switch (d)
            {
            case DropKind::Left: return "the other player left";
            case DropKind::TimedOut: return "the other player timed out";
            case DropKind::Other: return "the connection didn't come back";
            case DropKind::WeLeft: return "this player left (Quit Game)";
            case DropKind::None: break;
            }
            return "-";
        }

    private:
        Stage m_stage = Stage::Idle;
        DropKind m_why = DropKind::None;
        uint64_t m_sinceMs = 0;
        int m_settled = 0;

        void Stop(SessionEndOut& o, uint64_t now)
        {
            m_stage = Stage::Settling;
            m_sinceMs = now;
            m_settled = 0;
            o.stopNetwork = true;
            o.showLeft = m_why != DropKind::WeLeft;
            o.log = m_why == DropKind::Left       ? "the other player left: the network stops; the session ends once the characters are handed back"
                    : m_why == DropKind::TimedOut ? "the other player timed out: the network stops; the session ends once the characters are handed back"
                    : m_why == DropKind::WeLeft   ? "this player left the session: the session ends once the characters are handed back"
                                                  : "the connection didn't come back in 5 s: the network stops; the session ends once the characters are handed back";
        }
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
        // Host: a live join is on (the record went out, this game plays on, the guest hasn't reported its load).
        bool LivePending() const { return m_livePending; }
        // Guest: the hold that came (or the record loaded) is a live one: the host plays on meanwhile.
        bool Live() const { return m_live; }
        // Guest: a JoinHold came and its record isn't loaded yet.
        bool HoldPending() const { return m_holdPending; }

        // Host: a save record goes to the guest now. Freezes and sends JoinHold (before the record).
        // Open items day (16 Dec 2026): `live`: this game doesn't freeze; it plays on while the guest loads, and
        // everything it changes meanwhile reaches the guest after the record (the guest's inboxes hold it until
        // its game is loaded). JoinHold says so (kJoinLive); the guest still settles and reports, and the
        // resume that answers it ends the join at once. A live hold while a frozen one waits stays frozen.
        FreezeOut HostBegin(uint64_t now, bool live = false)
        {
            FreezeOut o;
            if (m_self != sync::Player::Host)
                return o;
            m_serial++;
            m_sinceMs = now;
            m_resumeAtMs = 0;
            o.send = true;
            o.type = sync::SyncMessage::JoinHold;
            o.message.serial = m_serial;
            if (live && !m_frozen)
            {
                m_livePending = true;
                o.message.flags = sync::kJoinLive;
                o.log = "the guest joins: this game plays on while it loads; the save record follows";
                return o;
            }
            m_livePending = false;
            o.freeze = !m_frozen;
            m_frozen = true;
            o.log = "frozen for the guest's join; the save record follows";
            return o;
        }

        // Host: the guest's JoinReady. Sends JoinResume; the host resumes after half the round trip plus
        // the guest's own latency for taking a message in (JoinReady.delayMs: its game takes messages in
        // once a frame, a frame after they arrive; its frames right after a load are slow).
        FreezeOut OnReady(const sync::JoinSignal& m, float rttMs, uint64_t now)
        {
            FreezeOut o;
            if (m_self == sync::Player::Host && m_livePending && m.serial == m_serial)
            {
                // Live: nothing to resume here; the guest resumes as the answer arrives.
                m_livePending = false;
                o.send = true;
                o.type = sync::SyncMessage::JoinResume;
                o.message.serial = m_serial;
                o.message.flags = sync::kJoinLive;
                o.unfreeze = true; // the join is over: the box closes, asks for our game are held off
                o.log = "the guest is in (this game played on): resume sent";
                return o;
            }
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

        // Guest: the host's JoinHold (its record follows). Review S7: one can come while this game still
        // settles (or waits for the resume of) the previous record; that readiness was the old record's,
        // so nothing is sent for the new serial until its own record has loaded and settled.
        FreezeOut OnHold(const sync::JoinSignal& m, uint64_t now)
        {
            FreezeOut o;
            if (m_self != sync::Player::Guest)
                return o;
            m_serial = m.serial;
            m_holdPending = true;
            m_readySent = false;
            m_sinceMs = now;
            m_live = (m.flags & sync::kJoinLive) != 0;
            o.log = m_frozen ? (m_live ? "the host sends another record (it plays on): waiting for it" : "the host froze again for another record: waiting for it")
                             : (m_live ? "the host sends its save record for our join (it plays on meanwhile)" : "the host froze for our join; its save record follows");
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
            m_loadedSerial = m_serial;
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
            if (m_self != sync::Player::Guest || !m_frozen || m_readySent || m_holdPending)
                return o;
            uint64_t age = now - m_sinceMs;
            if (!(age >= kSettleMaxMs || (steady && age >= kSettleMinMs)))
                return o;
            m_readySent = true;
            m_sinceMs = now;
            o.send = true;
            o.type = sync::SyncMessage::JoinReady;
            o.message.serial = m_loadedSerial;
            o.message.delayMs = static_cast<uint16_t>(takeInMs > kMaxDelayMs ? kMaxDelayMs : takeInMs);
            o.log = steady ? "our frames settled: ready sent" : "our frames didn't settle in 3 s: ready sent anyway";
            return o;
        }

        // Guest: the host's JoinResume.
        FreezeOut OnResume(const sync::JoinSignal& m)
        {
            FreezeOut o;
            if (m_self != sync::Player::Guest || !m_frozen || m_holdPending || !m_readySent || m.serial != m_loadedSerial)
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
            if (m_livePending && now - m_sinceMs > kHostTimeoutMs)
            {
                m_livePending = false;
                o.unfreeze = true;
                o.log = "the guest never reported its load in 90 s: the live join ends";
                return o;
            }
            // Review NET-07: a guest whose JoinHold came while it wasn't frozen (from its title) and whose record never
            // did waited for good: the timeout below only ran once frozen, and the hold kept the title's ask off.
            if (m_self == sync::Player::Guest && m_holdPending && !m_frozen && now - m_sinceMs > kHostTimeoutMs)
            {
                m_holdPending = false;
                o.log = "no save record 90 s after the host's JoinHold: the hold ends";
                return o;
            }
            if (!m_frozen)
                return o;
            if (m_self == sync::Player::Host && m_resumeAtMs != 0 && now >= m_resumeAtMs)
            {
                m_frozen = false;
                m_resumeAtMs = 0;
                o.unfreeze = true;
                o.log = "resumed with the guest";
            }
            else if ((m_self == sync::Player::Host || m_readySent || m_holdPending) &&
                     now - m_sinceMs > (m_self == sync::Player::Host || m_holdPending ? kHostTimeoutMs : kGuestTimeoutMs))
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
            m_livePending = false;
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
        bool m_livePending = false; // host: a live join's record is out, the guest's JoinReady not in yet
        bool m_live = false;        // guest: the last JoinHold was live
        bool m_holdPending = false;
        bool m_readySent = false;
        uint32_t m_serial = 0;       // host: the last JoinHold sent; guest: the last one received
        uint32_t m_loadedSerial = 0; // guest: the JoinHold whose record is loaded here (settling or ready)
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

    // ---- Steam's invite dialog (bot CoopTest 13 only) -------------------------------------------------
    //
    // Players invite from Steam's friends list: our rich presence connect_private gives it "Invite to
    // Play". Steam's own invite dialog for our lobby (ISteamFriends::ActivateGameOverlayInviteDialog) is
    // only opened by the bot; the checks below say why it can't open.

    enum class InviteDialog : uint8_t
    {
        Open,          // opened for our lobby
        CommandLineSession, // --host / --join on the command line: invites are off
        InvitesOff,    // invites=0
        InCoop,        // a co-op game is on with the other player connected
        Joining,       // this game is joining someone else's (the guest flow runs)
        Guest,         // this game is the guest of a live session (it can invite once that ends, M19)
        LocalLobby,    // lobby=local (tests): there's no Steam lobby
        NoSteam,       // the game's Steam isn't up
        Offline,       // Steam isn't logged on: no lobby can be opened
        LobbyNotOpen,  // our lobby is being created
        OverlayOff,    // ISteamUtils::IsOverlayEnabled is false (off in Steam, or not hooked yet)
    };

    struct InviteDialogContext
    {
        bool invitesOn = false;      // InvitesWanted()
        bool commandLineSession = false; // ExplicitSession()
        bool localLobby = false;
        bool connected = false;      // a session with the other player connected
        bool joining = false;        // the guest flow runs
        bool guest = false;          // the runtime session is a guest's (armed or live)
        bool steamReady = false;
        bool loggedOn = false;
        uint64_t ownLobby = 0;
        bool overlayEnabled = false;
    };

    inline InviteDialog CheckInviteDialog(const InviteDialogContext& c)
    {
        if (c.commandLineSession)
            return InviteDialog::CommandLineSession;
        if (!c.invitesOn)
            return InviteDialog::InvitesOff;
        if (c.connected)
            return InviteDialog::InCoop;
        if (c.joining)
            return InviteDialog::Joining;
        if (c.guest)
            return InviteDialog::Guest;
        if (c.localLobby)
            return InviteDialog::LocalLobby;
        if (!c.steamReady)
            return InviteDialog::NoSteam;
        if (!c.loggedOn)
            return InviteDialog::Offline;
        if (c.ownLobby == 0)
            return InviteDialog::LobbyNotOpen;
        if (!c.overlayEnabled)
            return InviteDialog::OverlayOff;
        return InviteDialog::Open;
    }

    // The status box's text (lines of at most 45 characters, as the game's own boxes).
    inline const char* InviteDialogText(InviteDialog d)
    {
        switch (d)
        {
        case InviteDialog::Open: return "Steam invite: pick a friend\r\nin the Steam overlay.";
        case InviteDialog::CommandLineSession: return "Steam invites are off:\r\nthe command line sets up the game\r\n(--host / --join).";
        case InviteDialog::InvitesOff: return "Steam invites are off\r\n(invites=0 in enhanced-debug.ini).";
        case InviteDialog::InCoop: return "You are already in a co-op game.";
        case InviteDialog::Joining: return "Steam invite: you are joining\r\na friend's game.";
        case InviteDialog::Guest: return "Steam invite: you are in a friend's game.\r\nYou can invite once it ends.";
        case InviteDialog::LocalLobby: return "Steam invite: not with lobby=local\r\n(the test lobby on this PC).";
        case InviteDialog::NoSteam: return "Steam invite: Steam isn't running.";
        case InviteDialog::Offline: return "Steam invite: Steam is offline.\r\nInvites need Steam to be online.";
        case InviteDialog::LobbyNotOpen: return "Steam invite: your lobby isn't open yet.\r\nTry again in a few seconds.";
        case InviteDialog::OverlayOff:
            return "Steam invite: the Steam overlay isn't on.\r\nTurn it on in Steam (Settings, In Game)\r\nand restart the game.";
        }
        return "";
    }

    // For the log.
    inline const char* InviteDialogWhy(InviteDialog d)
    {
        switch (d)
        {
        case InviteDialog::Open: return "opened";
        case InviteDialog::CommandLineSession: return "not opened: the command line sets up a session (--host / --join), so invites are off";
        case InviteDialog::InvitesOff: return "not opened: invites=0";
        case InviteDialog::InCoop: return "not opened: a co-op game is on and the other player is connected";
        case InviteDialog::Joining: return "not opened: this game is joining someone else's";
        case InviteDialog::Guest: return "not opened: this game is a guest in a live session (it can invite once that ends)";
        case InviteDialog::LocalLobby: return "not opened: lobby=local has no Steam lobby";
        case InviteDialog::NoSteam: return "not opened: the game's Steam isn't up";
        case InviteDialog::Offline: return "not opened: Steam isn't logged on, so there's no lobby";
        case InviteDialog::LobbyNotOpen: return "not opened: our lobby isn't open yet";
        case InviteDialog::OverlayOff: return "not opened: IsOverlayEnabled is false (off in Steam, or not hooked into the game yet)";
        }
        return "?";
    }
}
