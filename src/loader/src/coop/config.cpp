// biorand-coop.ini loading and the network start-up (see config.h and transport.h).

#include "coop.h"
#include "transport.h"

#include "../loader.h"
#include "../log.h"

#include <cstdio>
#include <string>
#include <vector>

namespace
{
    biorand::coop::CoopConfig s_config;
    bool s_loaded;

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
        uint64_t h = biorand::coop::net::kFnvOffset;
        if (self != nullptr && GetModuleFileNameW(self, path, MAX_PATH) != 0)
        {
            HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (f != INVALID_HANDLE_VALUE)
            {
                std::vector<uint8_t> buf(64 * 1024);
                DWORD read = 0;
                while (ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr) && read != 0)
                    h = biorand::coop::net::Fnv1a64(buf.data(), read, h);
                CloseHandle(f);
            }
        }
        std::snprintf(out, sizeof(out), "dll-%08x", static_cast<unsigned>(h ^ (h >> 32)));
    }
}

namespace biorand::coop
{
    const CoopConfig& GetConfig()
    {
        return s_config;
    }

    void LoadConfig(const wchar_t* iniPath, const std::string& commandLineIni, const std::vector<std::string>& commandLineWarnings)
    {
        std::vector<std::string> warnings;
        for (const auto& w : commandLineWarnings)
            Log("coop: command line: %s", w.c_str());
        if (!commandLineIni.empty())
        {
            std::string shown = commandLineIni;
            for (auto& c : shown)
                if (c == '\n')
                    c = ' ';
            Log("coop: command line:%s(after biorand-coop.ini%s)", shown.c_str(), iniPath != nullptr ? "" : ", which isn't there");
        }
        s_config = ParseCoopIni((iniPath != nullptr ? ReadTextFile(iniPath) : std::string()) + commandLineIni, &warnings);
        s_loaded = true;
        for (const auto& w : warnings)
            Log("coop: biorand-coop.ini: %s", w.c_str());
        const GameOptions& g = s_config.game;
        auto character = g.character == PlayerCharacter::Billy ? "billy" : g.character == PlayerCharacter::Rebecca ? "rebecca" : "keep";
        auto partner = g.partner == PartnerMode::Network ? "network" : g.partner == PartnerMode::Puppet ? "puppet" : "ai";
        Log("coop: config %s character=%s zap=%d partner=%s puppet_motion=%d puppet_damage=%d puppet_weapon=%d park=%d "
            "interp_delay=%d send_hz=%d inventory_pause=%s background=%d character_on_load=%d state_log=%d overlay=%d",
            s_config.session ? (s_config.role == net::Role::Host ? "session host" : "session guest") : "no session",
            character, g.blockZap ? 0 : 1, partner, g.puppetMotion, g.puppetNoDamage ? 0 : 1, g.puppetWeapon ? 1 : 0,
            g.park ? 1 : 0, g.interpDelayMs, g.sendHz, g.menuPause == menu::Policy::Always ? "1" : g.menuPause == menu::Policy::Never ? "0" : "coop", g.background ? 1 : 0,
            g.characterOnLoad ? 1 : 0, g.stateLog, g.overlay ? 1 : 0);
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

    void StartNetwork(const char* exeBuild)
    {
        // A plain [coop] file only enables the multi-instance support and the experiments; the network
        // needs an explicit role.
        if (!s_config.session)
        {
            Log("coop: no role= in biorand-coop.ini (or --host / --join); the network is off");
            return;
        }

        net::Config nc;
        nc.host = s_config.role == net::Role::Host;
        net::JoinText(nc.peerHost, sizeof(nc.peerHost), s_config.peer.c_str());
        nc.port = s_config.port;
        nc.localPort = s_config.localPort;
        net::JoinText(nc.bindAddress, sizeof(nc.bindAddress), s_config.bindAddress.c_str());
        net::JoinText(nc.playerName, sizeof(nc.playerName), s_config.name.c_str());
        net::JoinText(nc.exeBuild, sizeof(nc.exeBuild), exeBuild);
        LoaderVersion(nc.loaderVersion);
        nc.modsHash = ModsHash();
        nc.link = s_config.steam ? net::LinkKind::Steam : net::LinkKind::Udp;
        nc.peerSteamId = s_config.peerSteamId;
        nc.steamApi = s_config.steamApi == "messages" ? net::SteamApi::Messages
                      : s_config.steamApi == "p2p"    ? net::SteamApi::P2P
                                                      : net::SteamApi::Auto;
        nc.steamChannel = s_config.steamChannel;
        nc.gameFrames = true;
        nc.impair = s_config.impair;
        if (s_config.steam)
            Log("coop: role=%s transport=steam peer_steamid=%llu steam_api=%s steam_channel=%d name=%s",
                nc.host ? "host" : "guest", static_cast<unsigned long long>(nc.peerSteamId), s_config.steamApi.c_str(),
                nc.steamChannel, nc.playerName);
        else
            Log("coop: role=%s peer=%s port=%u local_port=%u bind=%s name=%s", nc.host ? "host" : "guest",
                nc.host ? "-" : nc.peerHost, static_cast<unsigned>(nc.port), static_cast<unsigned>(nc.localPort),
                nc.bindAddress, nc.playerName);
        Log("coop: handshake: protocol %u, exe \"%s\", loader %s, mods %016llx",
            static_cast<unsigned>(net::kProtocolVersion), nc.exeBuild, nc.loaderVersion,
            static_cast<unsigned long long>(nc.modsHash));
        if (!net::Start(nc))
            Log("coop: error: the network did not start; co-op is off");
    }
}
