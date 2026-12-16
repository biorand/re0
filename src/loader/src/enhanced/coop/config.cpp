// The co-op settings (enhanced-debug.ini's [coop] section, the command line) and the network start-up (see
// config.h and transport.h).

#include "coop.h"
#include "invite.h"
#include "transport.h"

#include "../debugdraw.h"
#include "../loader.h"
#include "../log.h"

#include <cstdio>
#include <string>
#include <vector>

namespace
{
    enhanced::coop::CoopConfig s_config;
    bool s_loaded;
    // #176: enhanced-debug.ini's [coop] settings (a runtime session is built on them), and the runtime
    // session's state.
    std::string s_baseText;
    enhanced::coop::CoopConfig s_pending; // the armed runtime session's config (live: s_config)
    enhanced::coop::CoopConfig s_file;    // enhanced-debug.ini's [coop] + the command line, as loaded
    bool s_explicit;                     // s_file sets up a session (not an invite's runtime one)
    int s_runtime;                       // 0 none, 1 armed (network only), 2 live
    char s_exeBuild[64];
    char s_loaderVersion[16];

    std::string ReadTextFile(const wchar_t* path)
    {
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return {};
        std::string text(64 * 1024, '\0');
        DWORD read = 0;
        if (!ReadFile(f, text.data(), static_cast<DWORD>(text.size()), &read, nullptr))
            read = 0;
        CloseHandle(f);
        text.resize(read);
        return text;
    }

    // The loader version both players must match: a hash of this DLL file. The git sha is only known
    // to the generator (the Docker build of the DLL has no .git), and a hash is exact: two copies of
    // the same DLL always match, and any rebuild with other code does not.
    void LoaderVersion(char (&out)[16])
    {
        HMODULE self = nullptr;
        wchar_t path[MAX_PATH] = {};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&LoaderVersion), &self);
        uint64_t h = enhanced::coop::net::kFnvOffset;
        if (self != nullptr && GetModuleFileNameW(self, path, MAX_PATH) != 0)
        {
            HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (f != INVALID_HANDLE_VALUE)
            {
                std::vector<uint8_t> buf(64 * 1024);
                DWORD read = 0;
                while (ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr) && read != 0)
                    h = enhanced::coop::net::Fnv1a64(buf.data(), read, h);
                CloseHandle(f);
            }
        }
        std::snprintf(out, sizeof(out), "dll-%08x", static_cast<unsigned>(h ^ (h >> 32)));
    }
}

namespace enhanced::coop
{
    const CoopConfig& GetConfig()
    {
        return s_config;
    }

    void SetSessionCharacter(PlayerCharacter character)
    {
        // Hold to swap (swap.h): the players swapped characters; the host stays the host.
        s_config.game.character = character;
    }

    bool LoadConfig(const wchar_t* debugIniPath, const std::string& commandLine, const std::vector<std::string>& commandLineWarnings)
    {
        for (const auto& w : commandLineWarnings)
            Log("coop: command line: %s", w.c_str());
        std::vector<std::string> warnings;
        DebugCoopSection debug;
        if (debugIniPath != nullptr)
            debug = DebugIniCoopSection(ReadTextFile(debugIniPath), &warnings);
        for (const auto& w : warnings)
            Log("coop: enhanced-debug.ini [coop]: %s", w.c_str());
        warnings.clear();
        s_baseText = debug.text;
        s_config = ParseCoopSettings(debug.text + commandLine, &warnings);
        s_file = s_config;
        s_explicit = s_config.session;
        // Invites only (or nothing at all) leave co-op off until someone joins.
        s_loaded = s_config.session || s_config.coopKeys;
        for (const auto& w : warnings)
            Log("coop: settings: %s", w.c_str());

        // The one line that says where co-op comes from in this game.
        if (s_config.session)
        {
            std::string shown = commandLine;
            for (auto& c : shown)
                if (c == '\n')
                    c = ' ';
            Log("coop: source: a session from the command line (%s; Steam invites off):%s",
                s_config.role == net::Role::Host ? "host" : "guest", shown.c_str());
        }
        else if (s_config.invites)
            Log("coop: source: Steam invites (lobby %s): single-player until someone joins", s_config.localLobby ? "local" : "steam");
        else
            Log("coop: source: none (invites=0 in enhanced-debug.ini): single-player");
        if (debug.present)
        {
            std::string shown;
            ForEachCoopLine(debug.text, [&](const std::string& key, std::string_view value) {
                shown += " " + key + "=" + std::string(value);
            });
            Log("coop: enhanced-debug.ini [coop]:%s", shown.empty() ? " (empty)" : shown.c_str());
        }
        if (!s_config.session && !debug.present)
            return false;

        const GameOptions& g = s_config.game;
        auto character = g.character == PlayerCharacter::Billy ? "billy" : g.character == PlayerCharacter::Rebecca ? "rebecca" : "keep";
        auto partner = g.partner == PartnerMode::Network ? "network" : g.partner == PartnerMode::Puppet ? "puppet" : "ai";
        Log("coop: config %s character=%s zap=%d partner=%s puppet_motion=%d puppet_damage=%d puppet_weapon=%d park=%d "
            "interp_delay=%d send_hz=%d background=%d character_on_load=%d state_log=%d overlay=%d",
            s_config.session ? (s_config.role == net::Role::Host ? "session host" : "session guest") : "no session",
            character, g.blockZap ? 0 : 1, partner, g.puppetMotion, g.puppetNoDamage ? 0 : 1, g.puppetWeapon ? 1 : 0,
            g.park ? 1 : 0, g.interpDelayMs, g.sendHz, g.background ? 1 : 0,
            g.characterOnLoad ? 1 : 0, g.stateLog, g.overlay ? 1 : 0);
        return true;
    }
    void NetDebugImpair(uint32_t delayMs, uint32_t jitterMs, uint32_t lossPermyriad, bool reorder)
    {
        if (!s_config.session)
            return;
        net::Impairment s;
        s.delayMs = delayMs;
        s.jitterMs = jitterMs;
        s.lossPermyriad = lossPermyriad;
        s.reorder = reorder;
        net::SetImpairment(s);
    }

    void NetDebugCut(uint32_t ms)
    {
        if (s_config.session)
            net::Blackhole(ms);
    }

    void NetDebugReset()
    {
        if (s_config.session)
            net::ResetConnection("debug: connection drop test");
    }

    const char* NetDebugText()
    {
        static char s_text[48];
        if (!s_config.session)
            return "";
        net::FormatImpairment(net::GetImpairment(), s_text, sizeof(s_text));
        return s_text;
    }

    bool Enabled()
    {
        return s_loaded;
    }

    // Starts the network for `cfg`. hideNames: a runtime (invite) session, whose names come from Steam
    // and never go into the log.
    bool StartNetworkFor(const CoopConfig& cfg, bool hideNames)
    {
        net::Config nc;
        nc.host = cfg.role == net::Role::Host;
        net::JoinText(nc.peerHost, sizeof(nc.peerHost), cfg.peer.c_str());
        nc.port = cfg.port;
        nc.localPort = cfg.localPort;
        net::JoinText(nc.bindAddress, sizeof(nc.bindAddress), cfg.bindAddress.c_str());
        net::JoinText(nc.playerName, sizeof(nc.playerName), cfg.name.c_str());
        net::JoinText(nc.exeBuild, sizeof(nc.exeBuild), s_exeBuild);
        net::JoinText(nc.loaderVersion, sizeof(nc.loaderVersion), LoaderVersionText());
        nc.modsHash = ModsHash();
        nc.link = cfg.steam ? net::LinkKind::Steam : net::LinkKind::Udp;
        nc.peerSteamId = cfg.peerSteamId;
        nc.steamApi = cfg.steamApi == "messages" ? net::SteamApi::Messages
                      : cfg.steamApi == "p2p"    ? net::SteamApi::P2P
                                                 : net::SteamApi::Auto;
        nc.steamChannel = cfg.steamChannel;
        nc.gameFrames = true;
        nc.impair = cfg.impair;
        nc.hideNames = hideNames;
        // The guest plays the character the host doesn't control (protocol 16).
        nc.guestCharacter = cfg.game.character == PlayerCharacter::Billy ? net::Character::Rebecca : net::Character::Billy;
        const char* shownName = hideNames ? "(hidden)" : nc.playerName;
        if (cfg.steam)
        {
            char peer[8];
            invite::RedactId(nc.peerSteamId, peer);
            Log("coop: role=%s transport=steam peer_steamid=%s steam_api=%s steam_channel=%d name=%s",
                nc.host ? "host" : "guest", nc.peerSteamId != 0 ? peer : "(any)", cfg.steamApi.c_str(), nc.steamChannel, shownName);
        }
        else
            Log("coop: role=%s peer=%s port=%u local_port=%u bind=%s name=%s", nc.host ? "host" : "guest",
                nc.host ? "-" : nc.peerHost, static_cast<unsigned>(nc.port), static_cast<unsigned>(nc.localPort),
                nc.bindAddress, shownName);
        Log("coop: handshake: protocol %u, exe \"%s\", loader %s, mods %016llx",
            static_cast<unsigned>(net::kProtocolVersion), nc.exeBuild, nc.loaderVersion,
            static_cast<unsigned long long>(nc.modsHash));
        if (!net::Start(nc))
        {
            Log("coop: error: the network did not start; co-op is off");
            return false;
        }
        return true;
    }

    const char* LoaderVersionText()
    {
        if (s_loaderVersion[0] == '\0')
            LoaderVersion(s_loaderVersion);
        return s_loaderVersion;
    }

    void StartNetwork(const char* exeBuild)
    {
        net::JoinText(s_exeBuild, sizeof(s_exeBuild), exeBuild);
        // Only a session from the command line starts the network here (invites: ArmRuntimeSession).
        if (!s_config.session)
            return;
        StartNetworkFor(s_config, false);
    }

    // ---- #176: a session started at runtime (Steam invites) ----------------------------------------

    void SetExeBuild(const char* exeBuild) { net::JoinText(s_exeBuild, sizeof(s_exeBuild), exeBuild); }

    // Not s_config: a runtime session that went live replaces it (session = true).
    const CoopConfig& FileConfig() { return s_file; }
    bool ExplicitSession() { return s_explicit; }
    bool InvitesWanted() { return !s_explicit && s_file.invites; }

    bool ArmRuntimeSession(const RuntimeSession& rs)
    {
        if (s_explicit)
            return false;
        std::string ini = s_baseText + "\n[coop]\n";
        ini += rs.host ? "role=host\n" : "role=guest\n";
        // The host keeps the character it controls (a game re-formed after a drop); the guest's comes from the
        // host's HelloReply when it goes live (GoLiveRuntimeSession).
        if (rs.host)
            ini += rs.character == 2 ? "character=billy\n" : "character=rebecca\n";
        if (rs.steam)
        {
            ini += "transport=steam\n";
            ini += "peer_steamid=" + std::to_string(rs.peerSteamId) + "\n";
        }
        else
        {
            ini += "transport=udp\nbind=127.0.0.1\n";
            ini += "port=" + std::to_string(rs.port) + "\n";
            if (!rs.host)
                ini += "peer=" + rs.peerHost + "\n";
        }
        if (!rs.name.empty())
            ini += "name=" + rs.name + "\n";
        std::vector<std::string> warnings;
        CoopConfig cfg = ParseCoopSettings(ini, &warnings);
        for (const auto& w : warnings)
            Log("coop: invite session: %s", w.c_str());
        if (!cfg.session)
            return false;
        if (s_runtime == 2)
        {
            // Live already (connected or reconnecting): only the peer changes. A role change waits for the session's
            // end (EndRuntimeSession, M19).
            if (cfg.role != s_config.role)
            {
                Log("coop: invite: this game is the %s of its co-op session; restart the game to change roles",
                    s_config.role == net::Role::Host ? "host" : "guest");
                return false;
            }
            net::Stop();
            s_config.peerSteamId = cfg.peerSteamId;
            s_config.peer = cfg.peer;
            s_config.port = cfg.port;
            Log("coop: invite: the live session's network restarts for a new %s", cfg.role == net::Role::Host ? "guest" : "host");
            return StartNetworkFor(s_config, rs.steam);
        }
        if (s_runtime == 1)
            net::Stop();
        s_pending = cfg;
        s_runtime = 1;
        Log("coop: invite: network armed as %s (nothing else in the game changes until the other player connects)",
            cfg.role == net::Role::Host ? "host" : "guest");
        if (!StartNetworkFor(s_pending, rs.steam))
        {
            s_runtime = 0;
            return false;
        }
        return true;
    }

    void DisarmRuntimeSession(const char* why)
    {
        if (s_runtime != 1)
            return;
        net::Stop();
        s_runtime = 0;
        Log("coop: invite: network stopped (%s); still single-player", why);
    }

    void EndRuntimeSession(const char* why)
    {
        if (s_runtime != 2)
            return;
        net::Stop();
        bool wasHost = s_config.role == net::Role::Host;
        s_config = s_file;
        s_loaded = s_file.session || s_file.coopKeys;
        s_runtime = 0;
        RevertSessionPatches();
        SyncSessionEnded();
        debugdraw::SetStatus(nullptr);
        Log("coop: invite: the session as %s ended (%s): no session again (single-player options, the co-op status line off); "
            "either role can come next",
            wasHost ? "host" : "guest", why);
    }

    int RuntimeSessionState() { return s_runtime; }
    bool RuntimeSessionHost() { return (s_runtime == 1 ? s_pending : s_config).role == net::Role::Host; }

    bool GoLiveRuntimeSession()
    {
        if (s_runtime != 1)
            return false;
        s_config = s_pending;
        s_loaded = true;
        s_runtime = 2;
        if (s_config.role == net::Role::Guest)
        {
            // Protocol 13: the host chose our character (the one it doesn't control: it keeps its own when a
            // session is re-formed from a game that goes on).
            auto c = net::AssignedCharacter() == net::Character::Rebecca ? PlayerCharacter::Rebecca : PlayerCharacter::Billy;
            if (c != s_config.game.character)
                Log("coop: invite: the host plays %s: this game plays %s", c == PlayerCharacter::Billy ? "Rebecca" : "Billy",
                    c == PlayerCharacter::Billy ? "Billy" : "Rebecca");
            s_config.game.character = c;
        }
        const GameOptions& g = s_config.game;
        Log("coop: invite: the session is live as %s: co-op hooks go in now (character=%s sync=%d story=%d enemies=%d)",
            s_config.role == net::Role::Host ? "host" : "guest", g.character == PlayerCharacter::Billy ? "billy" : "rebecca",
            g.sync ? 1 : 0, g.story ? 1 : 0, g.enemies ? 1 : 0);
        return true;
    }
}
