#pragma once

// biorand-coop.ini, the switch that turns co-op on (pure parsing; config.cpp reads the file).
//
//   [coop]
//   role=host            host | guest
//   peer=192.168.1.20    guest only: the host's address or name
//   port=27350           host: port to listen on; guest: the host's port
//   local_port=0         guest only: local port to bind (0 = any)
//   bind=127.0.0.1       local address to bind; 127.0.0.1 (default for now) = this PC only, no
//                        firewall prompt; 0.0.0.0 for LAN / internet play
//   name=Ted             player name shown to the other player
//
// Other keys in [coop] are kept as they are for the game side (e.g. character=), read with
// GetString / GetInt. Keys and section names are case-insensitive; ';' and '#' start comments.

#include "net_format.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace biorand::coop
{
    struct CoopConfig
    {
        net::Role role = net::Role::Host;
        std::string peer = "127.0.0.1";
        uint16_t port = net::kDefaultPort;
        uint16_t localPort = 0;
        std::string bindAddress = "127.0.0.1";
        std::string name = "Player";
        // Every key=value of [coop], keys lowercased, in file order.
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
        int GetInt(std::string_view key, int def = 0) const
        {
            auto v = Find(key);
            if (v == nullptr || v->empty())
                return def;
            char* end = nullptr;
            long n = std::strtol(v->c_str(), &end, 0);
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

    // Parses biorand-coop.ini. Problems (bad role, bad port) are added to warnings and the
    // default is kept, so a typo never stops the game.
    inline CoopConfig ParseCoopIni(std::string_view text, std::vector<std::string>* warnings = nullptr)
    {
        CoopConfig cfg;
        auto warn = [&](std::string msg) {
            if (warnings != nullptr)
                warnings->push_back(std::move(msg));
        };
        if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF")
            text.remove_prefix(3);
        bool inCoop = false;
        while (!text.empty())
        {
            size_t eol = text.find('\n');
            std::string_view line = TrimIni(text.substr(0, eol));
            text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
            if (line.empty() || line.front() == ';' || line.front() == '#')
                continue;
            if (line.front() == '[')
            {
                size_t close = line.find(']');
                inCoop = close != std::string_view::npos &&
                         CoopConfig::Lower(TrimIni(line.substr(1, close - 1))) == "coop";
                continue;
            }
            if (!inCoop)
                continue;
            size_t eq = line.find('=');
            if (eq == std::string_view::npos)
            {
                warn("ignoring line without '=': " + std::string(line));
                continue;
            }
            std::string key = CoopConfig::Lower(TrimIni(line.substr(0, eq)));
            std::string_view value = TrimIni(line.substr(eq + 1));
            // A trailing comment after the value.
            for (size_t i = 0; i < value.size(); i++)
                if ((value[i] == ';' || value[i] == '#') && i > 0 && (value[i - 1] == ' ' || value[i - 1] == '\t'))
                {
                    value = TrimIni(value.substr(0, i));
                    break;
                }
            cfg.values.emplace_back(key, std::string(value));
        }

        std::string role = CoopConfig::Lower(cfg.GetString("role", "host"));
        if (role == "guest" || role == "client")
            cfg.role = net::Role::Guest;
        else if (role != "host" && role != "server")
            warn("role=" + role + " is not host or guest; using host");
        if (auto peer = cfg.Find("peer"); peer && !peer->empty())
            cfg.peer = *peer;
        auto port = [&](const char* key, uint16_t def, bool allowZero) {
            int n = cfg.GetInt(key, def);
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
        return cfg;
    }
}
