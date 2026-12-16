#pragma once

// Where co-op's settings come from (pure parsing; config.cpp and main.cpp read the inputs). Players
// set nothing: Steam invites are on and every setting has a fixed default.
//
// 1. Steam invites (#176): with no session on the command line the game is single-player until
//    someone joins through an invite (Steam's friends list, Invite to Play); the invite starts a
//    session at runtime (config.cpp ArmRuntimeSession).
//
// 2. A fixed session from the command line (LAN without Steam, the test harness; CoopArgsToSettings):
//      re0hd.exe --host [address][:port] [--name Ted]
//      re0hd.exe --join address[:port] [--name Ted]
//      re0hd.exe --host --steam [steamid64]    re0hd.exe --join --steam <host's steamid64>
//    A session set up there turns invites off.
//
// 3. Developer and test switches: the [coop] section of enhanced-debug.ini (the gated test file, see
//    room.cpp; DebugIniCoopSection). The command line's switches come after it, so they win. Any
//    [coop] section there (even an empty one) also lets several games run on one PC.
//
//   [coop]
//   name=A               the player name (the command line's --name wins)
//   steam_api=auto       steam: auto | messages (ISteamNetworkingMessages002) | p2p (ISteamNetworking005)
//   steam_channel=0      steam: channel number (both players must use the same)
//   invites=1            0: no lobby, Steam invites are ignored
//   lobby=steam          steam: a private Steam lobby (the default) | local: tests on one PC (files in
//                        lobby_dir, UDP on 127.0.0.1, the bot's CoopTest 9 stands in for an invite)
//   lobby_dir=...        local: the shared folder (default %TEMP%\re0-enhanced-lobbies)
//   lobby_port=27350     local: the UDP port a host listens on
//   lobby_invite_only=0  local: 1 = enter only with a lobby invite, as a private Steam lobby (tests the knock)
//   invite_presence=1    0 (tests): never write rich presence (connect_private, enhanced_knock), so a
//                        second game on the same Steam account leaves the first one's alone
//   net_delay=75         a bad network on what THIS game sends (impair.h). Off unless set; the same
//   net_jitter=25        values on both games give a symmetric link (round trip = 2 x net_delay).
//   net_loss=2           Delay and jitter in ms, loss in percent (0.01 steps), net_reorder=1 lets
//   net_reorder=0        jitter reorder datagrams (default: in order).
//   save_slot_only=19    tests: a game save (execSave of one slot) to any other slot is refused, on host and guest
//   save_file=<path>     tests: this game's data0.bin is that local file, not the Steam Cloud's (ISteamRemoteStorage's
//                        calls for data0.bin go to it; save_redirect.cpp): a PC with its own save file, or none yet
//   ...                  and the in-game keys of GameOptions below (character=, partner=, puppet_*,
//                        sync=, story=, enemies=, state_log= ...)
//   The keys above don't turn co-op on by themselves; any in-game key does (Enabled() from the start,
//   for experiments without a session). The session keys (role=, peer=, port=, local_port=, bind=,
//   transport=, peer_steamid=) are not read there: a session comes from the command line only.
//   Fixed for every player, with no switch: the players collide (player_push.h), and the inventory
//   and map pause only while no other player plays in this player's room (menu_pause.h, M16).
//
// With a session (the command line's or an invite's), co-op needs nothing else: the host plays
// Rebecca and the guest Billy, zapping is off, the partner is the other player's network puppet,
// hits on it are dropped and the game keeps running unfocused. Every one of those can still be
// overridden by enhanced-debug.ini's [coop] section.
//
// Keys and section names are case-insensitive; ';' and '#' start comments. The last value of a
// key wins. All keys are listed on the Co-op wiki page.

#include "impair.h"
#include "invite.h"
#include "menu_pause.h"
#include "net_format.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace enhanced::coop
{
    enum class PlayerCharacter
    {
        Keep,
        Rebecca,
        Billy,
    };

    enum class PartnerMode
    {
        Ai,      // the game's partner AI (vanilla)
        Puppet,  // experiment: AI think off, placed from the local player by puppet_source
        Network, // the other player's character, from its PlayerState messages
    };

    enum class PuppetSource
    {
        None,
        Offset,
        Trail,
    };

    // The in-game side of the co-op settings (coop.cpp).
    struct GameOptions
    {
        PlayerCharacter character = PlayerCharacter::Keep;  // character=billy|rebecca
        bool characterOnLoad = true;            // character_on_load=0
        bool blockZap = false;                  // zap=0
        PartnerMode partner = PartnerMode::Ai;  // partner=ai|puppet|network
        PuppetSource source = PuppetSource::Offset; // puppet_source=offset|trail|none
        float offsetX = 120.0f;                 // puppet_offset=<x>,<z>
        float offsetZ = 0.0f;
        int delay = 60;                         // puppet_delay=<frames>
        int puppetMotion = 0;                   // puppet_motion=off|copy|index (0, 1, 2)
        bool puppetNoDamage = false;            // puppet_damage=0
        bool puppetWeapon = true;               // puppet_weapon=0: don't copy the remote weapon
        bool park = true;                       // park=0: leave the puppet in place when the remote is elsewhere
        int interpDelayMs = 100;                // interp_delay=<ms>
        int sendHz = 30;                        // send_hz=<n>
        int stateLog = 0;                       // state_log=<frames>
        bool flagWatch = false;                 // flag_watch=1
        bool background = false;                // background=1
        bool overlay = true;                    // overlay=0: no co-op status line
        bool netLog = true;                     // net_log=0: no periodic send/receive/RTT line
        bool sync = false;                      // sync=0: no shared world state (flags, bags, rooms)
        bool join = false;                      // join=0: the guest keeps its own game on connect
        int spareSlot = 19;                     // resync_slot=<1..20>: the save slot borrowed in memory
        bool sharedDeath = false;               // shared_death=0: one player's death doesn't end the other's game
        bool enemies = false;                   // enemies=0: each PC runs its own enemies (no M5 enemy sync)
        bool story = false;                     // story=0: no story sync (triggers, cutscene barrier, splits, spectating)
        bool leechSync = false;                 // leech_sync=0: no LeechPieces (0x1CC) for the leech-form Marcus (M6e, M7)
        bool effectLog = false;                 // effect_log=1 (tests): log every effect spawn (effect_glue.cpp)
    };

    struct CoopConfig
    {
        net::Role role = net::Role::Host;
        std::string peer = "127.0.0.1";
        uint16_t port = net::kDefaultPort;
        uint16_t localPort = 0;
        std::string bindAddress = "127.0.0.1";
        std::string name = "Player";
        int saveSlotOnly = -1; // save_slot_only=<1..20> in enhanced-debug.ini (tests): a save to any other slot is refused
        std::string saveFile;  // save_file=<path> in enhanced-debug.ini (tests): data0.bin is this local file (save_redirect.cpp)
        bool steam = false;            // transport=steam
        uint64_t peerSteamId = 0;      // peer_steamid
        std::string steamApi = "auto"; // steam_api: auto | messages | p2p
        int steamChannel = 0;          // steam_channel
        // role= is set (--host / --join, or an invite): a network session (the network starts, and
        // the session defaults apply).
        bool session = false;
        // #176: Steam invites (invites=, lobby=, lobby_dir=, lobby_port=).
        bool invites = true;
        bool lobbyInviteOnly = false;              // lobby=local: entering needs a lobby invite (the knock)
        bool invitePresence = true;                // invite_presence=0: no rich presence writes (tests)
        bool localLobby = false;
        std::string lobbyDir;
        uint16_t lobbyPort = net::kDefaultPort;
        // An in-game key (GameOptions) without role=: co-op is on from the start (Enabled()).
        bool coopKeys = false;
        GameOptions game;
        // net_*: the simulated bad network (all zero = none).
        net::Impairment impair;
        // Every key=value of [coop], keys lowercased, in order.
        std::vector<std::pair<std::string, std::string>> values;

        const std::string* Find(std::string_view key) const
        {
            std::string lower = Lower(key);
            for (auto it = values.rbegin(); it != values.rend(); ++it) // the last one wins
                if (it->first == lower)
                    return &it->second;
            return nullptr;
        }
        std::string GetString(std::string_view key, std::string_view def = {}) const
        {
            auto v = Find(key);
            return v ? *v : std::string(def);
        }
        // base 0: 0x.. hex, 0.. octal (flags and the like); ports are base 10 (review S12: "01234").
        int GetInt(std::string_view key, int def = 0, int base = 0) const
        {
            auto v = Find(key);
            if (v == nullptr || v->empty())
                return def;
            char* end = nullptr;
            long n = std::strtol(v->c_str(), &end, base);
            return end != nullptr && *end == '\0' ? static_cast<int>(n) : def;
        }

        static std::string Lower(std::string_view s)
        {
            std::string out(s);
            for (auto& c : out)
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            return out;
        }
    };

    inline std::string_view TrimIni(std::string_view s)
    {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
            s.remove_prefix(1);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
            s.remove_suffix(1);
        return s;
    }

    // Calls line(key, value) for every key=value of the [coop] section(s) of `text` (keys lowercased,
    // values trimmed, a trailing " ; comment" removed) and returns whether there was such a section.
    // Lines outside [coop] are skipped; a [coop] line without '=' is a warning.
    template <typename F>
    bool ForEachCoopLine(std::string_view text, F&& line, std::vector<std::string>* warnings = nullptr)
    {
        if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF")
            text.remove_prefix(3);
        bool inCoop = false;
        bool found = false;
        while (!text.empty())
        {
            size_t eol = text.find('\n');
            std::string_view l = TrimIni(text.substr(0, eol));
            text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
            if (l.empty() || l.front() == ';' || l.front() == '#')
                continue;
            if (l.front() == '[')
            {
                size_t close = l.find(']');
                std::string section = close != std::string_view::npos ? CoopConfig::Lower(TrimIni(l.substr(1, close - 1))) : "";
                inCoop = section == "coop";
                found = found || inCoop;
                continue;
            }
            if (!inCoop)
                continue;
            size_t eq = l.find('=');
            if (eq == std::string_view::npos)
            {
                if (warnings != nullptr)
                    warnings->push_back("ignoring line without '=': " + std::string(l));
                continue;
            }
            std::string key = CoopConfig::Lower(TrimIni(l.substr(0, eq)));
            std::string_view value = TrimIni(l.substr(eq + 1));
            // A trailing comment after the value.
            for (size_t i = 0; i < value.size(); i++)
                if ((value[i] == ';' || value[i] == '#') && i > 0 && (value[i - 1] == ' ' || value[i - 1] == '\t'))
                {
                    value = TrimIni(value.substr(0, i));
                    break;
                }
            line(key, value);
        }
        return found;
    }

    // The keys of a session: the command line (CoopArgsToSettings) or an invite (ArmRuntimeSession)
    // sets them, never enhanced-debug.ini.
    inline bool IsSessionKey(std::string_view key)
    {
        return key == "role" || key == "peer" || key == "port" || key == "local_port" || key == "bind" ||
               key == "transport" || key == "peer_steamid";
    }

    // enhanced-debug.ini's developer and test switches for co-op: its [coop] section, as settings text
    // for ParseCoopSettings ("[coop]\nkey=value\n..."), without the session keys (a warning each).
    // `present`: the file has a [coop] section (even an empty one): several games may run on one PC.
    struct DebugCoopSection
    {
        bool present = false;
        std::string text;
    };
    inline DebugCoopSection DebugIniCoopSection(std::string_view debugIni, std::vector<std::string>* warnings = nullptr)
    {
        DebugCoopSection out;
        std::string lines;
        out.present = ForEachCoopLine(debugIni, [&](const std::string& key, std::string_view value) {
            if (IsSessionKey(key))
            {
                if (warnings != nullptr)
                    warnings->push_back(key + "= is not read from enhanced-debug.ini: a session comes from the command line "
                                              "(--host / --join)");
                return;
            }
            lines += key;
            lines += '=';
            lines += value;
            lines += '\n';
        }, warnings);
        if (out.present)
            out.text = "[coop]\n" + lines;
        return out;
    }

    // Parses co-op settings text: [coop] lines, from enhanced-debug.ini (DebugIniCoopSection), the
    // command line (CoopArgsToSettings) and an invite's session, in that order. Problems (bad role,
    // bad port) are added to warnings and the default is kept, so a typo never stops the game.
    inline CoopConfig ParseCoopSettings(std::string_view text, std::vector<std::string>* warnings = nullptr)
    {
        CoopConfig cfg;
        auto warn = [&](std::string msg) {
            if (warnings != nullptr)
                warnings->push_back(std::move(msg));
        };
        ForEachCoopLine(text, [&](const std::string& key, std::string_view value) { cfg.values.emplace_back(key, std::string(value)); },
                        warnings);

        std::string role = CoopConfig::Lower(cfg.GetString("role", "host"));
        if (role == "guest" || role == "client")
            cfg.role = net::Role::Guest;
        else if (role != "host" && role != "server")
            warn("role=" + role + " is not host or guest; using host");
        if (auto peer = cfg.Find("peer"); peer && !peer->empty())
            cfg.peer = *peer;
        auto port = [&](const char* key, uint16_t def, bool allowZero) {
            int n = cfg.GetInt(key, def, 10);
            if (n < (allowZero ? 0 : 1) || n > 65535)
            {
                warn(std::string(key) + "=" + cfg.GetString(key) + " is not a port; using " + std::to_string(def));
                return def;
            }
            return static_cast<uint16_t>(n);
        };
        cfg.port = port("port", net::kDefaultPort, false);
        cfg.localPort = port("local_port", 0, true);
        if (auto bind = cfg.Find("bind"); bind && !bind->empty())
            cfg.bindAddress = *bind;
        if (auto name = cfg.Find("name"); name && !name->empty())
            cfg.name = name->substr(0, 31);

        std::string transport = CoopConfig::Lower(cfg.GetString("transport", "udp"));
        if (transport == "steam")
            cfg.steam = true;
        else if (transport != "udp" && !transport.empty())
            warn("transport=" + transport + " is not udp or steam; using udp");
        if (auto id = cfg.Find("peer_steamid"); id && !id->empty())
        {
            char* end = nullptr;
            unsigned long long n = std::strtoull(id->c_str(), &end, 10);
            if (end != nullptr && *end == '\0' && n != 0)
                cfg.peerSteamId = n;
            else
                warn("peer_steamid=" + *id + " is not a SteamID64 (a 17-digit number)");
        }
        std::string api = CoopConfig::Lower(cfg.GetString("steam_api", "auto"));
        if (api == "auto" || api == "messages" || api == "p2p")
            cfg.steamApi = api;
        else
            warn("steam_api=" + api + " is not auto, messages or p2p; using auto");
        int channel = cfg.GetInt("steam_channel", 0);
        if (channel < 0)
            warn("steam_channel=" + cfg.GetString("steam_channel") + " is negative; using 0");
        else
            cfg.steamChannel = channel;

        // Game options: the session defaults first, then every key in file order.
        GameOptions& g = cfg.game;
        cfg.session = !cfg.GetString("role", "").empty();
        if (cfg.session)
        {
            g.character = cfg.role == net::Role::Host ? PlayerCharacter::Rebecca : PlayerCharacter::Billy;
            g.blockZap = true;
            g.partner = PartnerMode::Network;
            g.puppetMotion = 1;
            g.puppetNoDamage = true;
            g.background = true;
            g.sync = true;
            g.join = true;
            g.sharedDeath = true;
            g.enemies = true;
            g.story = true;
            g.leechSync = true;
        }
        auto flag = [](const std::string& v) { return !(v == "0" || v == "off" || v == "false" || v == "no"); };
        auto number = [&](const std::string& key, const std::string& v, int def, int lo, int hi) {
            char* end = nullptr;
            long n = std::strtol(v.c_str(), &end, 0);
            if (v.empty() || end == nullptr || *end != '\0' || n < lo || n > hi)
            {
                warn(key + "=" + v + " is not a number from " + std::to_string(lo) + " to " + std::to_string(hi) +
                     "; using " + std::to_string(def));
                return def;
            }
            return static_cast<int>(n);
        };
        // A percentage with up to two decimals, e.g. 2 or 0.5 (net_loss=).
        auto percent = [&](const std::string& key, const std::string& v) -> uint32_t {
            char* end = nullptr;
            double d = std::strtod(v.c_str(), &end);
            if (v.empty() || end == nullptr || *end != '\0' || !(d >= 0.0 && d <= 100.0))
            {
                warn(key + "=" + v + " is not a percentage from 0 to 100; using 0");
                return 0;
            }
            return static_cast<uint32_t>(d * 100.0 + 0.5);
        };
        for (const auto& [key, raw] : cfg.values)
        {
            std::string v = CoopConfig::Lower(raw);
            if (key == "invites" || key == "lobby" || key == "lobby_dir" || key == "lobby_port" ||
                key == "lobby_invite_only" || key == "invite_presence")
                continue; // #176, below; they don't turn co-op on
            if (IsSessionKey(key) || key == "name" || key == "steam_api" || key == "steam_channel")
                continue; // above
            // The simulated bad network (impair.h): not an in-game key either.
            if (key == "net_delay")
                cfg.impair.delayMs = static_cast<uint32_t>(number(key, v, 0, 0, 5000));
            else if (key == "net_jitter")
                cfg.impair.jitterMs = static_cast<uint32_t>(number(key, v, 0, 0, 5000));
            else if (key == "net_loss")
                cfg.impair.lossPermyriad = percent(key, v);
            else if (key == "net_reorder")
                cfg.impair.reorder = flag(v);
            if (key == "save_slot_only")
            {
                // Tests (16 Dec 2026): a game save to any other slot is refused. Not an in-game key.
                cfg.saveSlotOnly = number(key, v, 0, 1, 20) - 1;
                continue;
            }            if (key == "save_file")
            {
                // Tests (16 Dec 2026): data0.bin is this local file (a guest PC with its own save file, or none). Not an
                // in-game key.
                cfg.saveFile = v;
                continue;
            }
            if (key.rfind("net_", 0) == 0 && key != "net_log")
            {
                if (key != "net_delay" && key != "net_jitter" && key != "net_loss" && key != "net_reorder")
                    warn("unknown key " + key);
                continue;
            }
            cfg.coopKeys = true;
            if (key == "character")
            {
                if (v == "billy")
                    g.character = PlayerCharacter::Billy;
                else if (v == "rebecca")
                    g.character = PlayerCharacter::Rebecca;
                else if (v == "keep" || v == "any")
                    g.character = PlayerCharacter::Keep;
                else
                    warn("character=" + raw + " is not billy or rebecca");
            }
            else if (key == "character_on_load")
                g.characterOnLoad = flag(v);
            else if (key == "zap")
                g.blockZap = !flag(v);
            else if (key == "partner")
            {
                if (v == "puppet")
                    g.partner = PartnerMode::Puppet;
                else if (v == "network" || v == "net")
                    g.partner = PartnerMode::Network;
                else if (v == "ai")
                    g.partner = PartnerMode::Ai;
                else
                    warn("partner=" + raw + " is not ai, puppet or network");
            }
            else if (key == "puppet_source")
                g.source = v == "offset" ? PuppetSource::Offset : v == "trail" ? PuppetSource::Trail : PuppetSource::None;
            else if (key == "puppet_offset")
            {
                char* end = nullptr;
                g.offsetX = static_cast<float>(std::strtod(v.c_str(), &end));
                if (end != nullptr && *end == ',')
                    g.offsetZ = static_cast<float>(std::strtod(end + 1, nullptr));
            }
            else if (key == "puppet_delay")
                g.delay = number(key, v, 60, 1, 511);
            else if (key == "puppet_motion")
                g.puppetMotion = v == "copy" ? 1 : v == "index" ? 2 : 0;
            else if (key == "puppet_damage")
                g.puppetNoDamage = !flag(v);
            else if (key == "puppet_weapon")
                g.puppetWeapon = flag(v);
            else if (key == "park")
                g.park = flag(v);

            else if (key == "interp_delay")
                g.interpDelayMs = number(key, v, 100, 0, 1000);
            else if (key == "send_hz")
                g.sendHz = number(key, v, 30, 1, 60);
            else if (key == "state_log")
                g.stateLog = number(key, v, 0, 0, 100000);
            else if (key == "flag_watch")
                g.flagWatch = flag(v);

            else if (key == "background")
                g.background = flag(v);
            else if (key == "overlay")
                g.overlay = flag(v);
            else if (key == "net_log")
                g.netLog = flag(v);
            else if (key == "sync")
                g.sync = flag(v);
            else if (key == "join")
                g.join = flag(v);
            else if (key == "shared_death")
                g.sharedDeath = flag(v);
            else if (key == "enemies")
                g.enemies = flag(v);
            else if (key == "story")
                g.story = flag(v);
            else if (key == "leech_sync")
                g.leechSync = flag(v);
            else if (key == "effect_log")
                g.effectLog = flag(v);
            else if (key == "resync_slot")
                g.spareSlot = number(key, v, 20, 1, 20) - 1;
            else
                warn("unknown key " + key);
        }

        // #176: Steam invites.
        cfg.invites = flag(CoopConfig::Lower(cfg.GetString("invites", "1")));
        std::string lobbyKind = CoopConfig::Lower(cfg.GetString("lobby", "steam"));
        if (lobbyKind == "local")
            cfg.localLobby = true;
        else if (lobbyKind != "steam" && !lobbyKind.empty())
            warn("lobby=" + lobbyKind + " is not steam or local; using steam");
        cfg.lobbyDir = cfg.GetString("lobby_dir");
        cfg.lobbyPort = port("lobby_port", net::kDefaultPort, false);
        cfg.lobbyInviteOnly = flag(CoopConfig::Lower(cfg.GetString("lobby_invite_only", "0")));
        cfg.invitePresence = flag(CoopConfig::Lower(cfg.GetString("invite_presence", "1")));
        return cfg;
    }

    // A command line split the way the C runtime does for the common cases: spaces separate, double
    // quotes group (and are removed). No backslash escapes: nothing here needs them.
    inline std::vector<std::string> SplitCommandLine(std::string_view s)
    {
        std::vector<std::string> args;
        std::string cur;
        bool quoted = false, any = false;
        for (char c : s)
        {
            if (c == '"')
            {
                quoted = !quoted;
                any = true;
            }
            else if ((c == ' ' || c == '\t') && !quoted)
            {
                if (any)
                    args.push_back(std::move(cur));
                cur.clear();
                any = false;
            }
            else
            {
                cur += c;
                any = true;
            }
        }
        if (any)
            args.push_back(std::move(cur));
        return args;
    }

    // The co-op switches of the game's command line (e.g. Steam's launch options): a fixed session,
    // as [coop] lines that go after enhanced-debug.ini's (the last value of a key wins, so they
    // override it):
    //   --host [address][:port]   host: listen on address (default 0.0.0.0) and port (default 27350)
    //   --join address[:port]     guest: connect to the host there (binds 0.0.0.0, or 127.0.0.1 for a
    //                             host on this PC: 127.x.x.x or localhost)
    //   --name <name>             the player name the other player sees
    //   --steam [steamid64]       the link goes through the Steam client (relayed) instead of UDP;
    //                             with --join the host's SteamID64 (required; --join then needs no
    //                             address), with --host the only account that may connect (optional)
    // A value follows a space or '=' (--join=192.168.0.4:27350). args[0] (the exe) is skipped. Returns
    // "" when neither --host nor --join is there.
    inline std::string CoopArgsToSettings(const std::vector<std::string>& args, std::vector<std::string>* warnings = nullptr)
    {
        auto warn = [&](std::string msg) {
            if (warnings != nullptr)
                warnings->push_back(std::move(msg));
        };
        // "address:port", ":port", "address" or "[v6]:port" -> address (may be empty), port ("" = default).
        auto split = [&](const std::string& v, std::string& address, std::string& port) {
            address = v;
            port.clear();
            if (!v.empty() && v.size() <= 5 && v.find_first_not_of("0123456789") == std::string::npos)
            {
                address.clear(); // --host 27350: a port alone
                port = v;
                if (std::atoi(v.c_str()) < 1 || std::atoi(v.c_str()) > 65535)
                {
                    warn("'" + v + "' is not a port; using the default");
                    port.clear();
                }
                return;
            }
            size_t colon = v.rfind(':');
            bool bracketed = !v.empty() && v.front() == '[';
            if (colon == std::string::npos || (!bracketed && v.find(':') != colon))
                return; // no port, or a bare IPv6 address
            address = v.substr(0, colon);
            port = v.substr(colon + 1);
            if (bracketed && address.size() >= 2 && address.back() == ']')
                address = address.substr(1, address.size() - 2);
            bool digits = !port.empty() && port.size() <= 5;
            for (char c : port)
                digits = digits && c >= '0' && c <= '9';
            if (!digits || std::atoi(port.c_str()) < 1 || std::atoi(port.c_str()) > 65535)
            {
                warn("'" + v + "': " + port + " is not a port; using the default");
                port.clear();
            }
        };
        std::string role, address, port, name, steamId;
        bool steam = false;
        for (size_t i = 1; i < args.size(); i++)
        {
            std::string key = args[i], value;
            bool hasValue = false;
            if (size_t eq = key.find('='); key.rfind("--", 0) == 0 && eq != std::string::npos)
            {
                value = key.substr(eq + 1);
                key = key.substr(0, eq);
                hasValue = true;
            }
            key = CoopConfig::Lower(key);
            if (key != "--host" && key != "--join" && key != "--name" && key != "--steam")
                continue; // the game's own arguments
            if (!hasValue && i + 1 < args.size() && args[i + 1].rfind("--", 0) != 0)
            {
                value = args[++i];
                hasValue = true;
            }
            if (key == "--name")
            {
                if (value.empty())
                    warn("--name needs a name");
                else
                    name = value;
                continue;
            }
            if (key == "--steam")
            {
                steam = true;
                steamId = value;
                continue;
            }
            if (!role.empty())
                warn(key + " after --" + role + ": the last one wins");
            role = key == "--host" ? "host" : "join";
            split(value, address, port);
        }
        if (role == "join" && steam && steamId.empty())
        {
            warn("--join --steam needs the host's SteamID64 (--steam 7656119...); co-op stays off");
            role.clear();
        }
        else if (role == "join" && !steam && address.empty())
        {
            warn("--join needs the host's address (--join 192.168.0.4:27350); co-op stays off");
            role.clear();
        }
        if (role.empty())
            return {};
        std::string ini = "\n[coop]\n";
        if (role == "host")
            ini += "role=host\nbind=" + (address.empty() ? std::string("0.0.0.0") : address) + "\n";
        else
        {
            std::string lower = CoopConfig::Lower(address);
            bool loopback = lower.rfind("127.", 0) == 0 || lower == "localhost";
            ini += "role=guest\n";
            if (!address.empty())
                ini += "peer=" + address + "\n";
            ini += std::string("bind=") + (loopback ? "127.0.0.1" : "0.0.0.0") + "\n";
        }
        if (!port.empty())
            ini += "port=" + port + "\n";
        if (steam)
        {
            ini += "transport=steam\n";
            if (!steamId.empty())
                ini += "peer_steamid=" + steamId + "\n";
        }
        if (!name.empty())
            ini += "name=" + name + "\n";
        return ini;
    }
}
