#pragma once

// Co-op transport: the connection of endpoint.h over a datagram link, on a background thread that
// owns the link; the game thread only touches queues, so Send/Receive never block on the network.
// Two links:
//  * UDP (the default) to a direct IP:port (LAN, localhost, or a forwarded port).
//  * Steam (steam_link.cpp): datagrams to a SteamID through the Steam client's relays, over
//    ISteamNetworkingMessages002 (reached through the game's old steam_api.dll) or, failing that,
//    the old ISteamNetworking005 P2P API. Uses the game's own Steam initialisation.
//
// Transport is a class so a test can run a host and a guest in one process; the game uses the
// single instance behind the free functions at the bottom.

#include "endpoint.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace biorand::coop::net
{
    enum class LinkKind
    {
        Udp,
        Steam,
    };

    enum class SteamApi
    {
        Auto,     // ISteamNetworkingMessages002 if the Steam client serves it, else ISteamNetworking005
        Messages, // ISteamNetworkingMessages002 only
        P2P,      // ISteamNetworking005 only
    };

    struct Config
    {
        bool host = true;
        LinkKind link = LinkKind::Udp;
        char peerHost[64] = "127.0.0.1"; // guest: the host's address or name
        uint16_t port = 27350;           // host: listen port; guest: the host's port
        uint16_t localPort = 0;          // guest: local port (0 = any)
        // Local address to bind. 127.0.0.1 (the default for now) only reaches games on this PC and
        // never triggers the Windows Firewall prompt; 0.0.0.0 for LAN or internet play.
        char bindAddress[64] = "127.0.0.1";
        char playerName[32] = "Player";
        uint64_t modsHash = 0;
        char exeBuild[64] = "";
        char loaderVersion[16] = "";
        uint32_t timeoutMs = 10000;
        // Steam link: the other player's SteamID64. Required for the guest (the host to connect to);
        // optional for the host (then only that account may connect; without it the host accepts
        // whoever sends a session request, which needs the SteamNetworkingMessages callback).
        uint64_t peerSteamId = 0;
        SteamApi steamApi = SteamApi::Auto;
        int steamChannel = 0; // Messages: local and remote channel; P2P: channel (the game sends none)
        // Prefix for log lines, e.g. "coop" -> "coop: net: ...". Tests use "host" / "guest".
        char logTag[16] = "coop";
    };

    class Transport
    {
    public:
        Transport();
        ~Transport();
        Transport(const Transport&) = delete;
        Transport& operator=(const Transport&) = delete;

        // Opens the link and starts the network thread. False if the UDP port can't be bound (the
        // Steam link starts even before Steam is up: it waits for the game's SteamAPI_Init).
        bool Start(const Config& config);
        // Tells the peer we are leaving and stops the thread. Safe to call when not started.
        void Stop();

        State GetState() const;
        const char* StateText() const { return StateName(GetState()); }

        // Game thread: queue a message (type >= kFirstGameMessage). False when not connected, the
        // type is reserved, or it is too large (reliable: 512 KiB; unreliable: one packet).
        bool SendReliable(uint16_t type, const void* data, size_t size);
        bool SendUnreliable(uint16_t type, const void* data, size_t size);
        // Game thread: the next received message, or false. Drain it every frame.
        bool Receive(uint16_t& type, std::vector<uint8_t>& payload);

        float RttMs() const;
        uint32_t PacketsLost() const;
        // Number of connections made so far (goes up on every connect and reconnect).
        uint32_t ConnectionCount() const;
        // The other player's name, and why the host refused us (guest, State::Rejected).
        std::string PeerName() const;
        std::string RejectText() const;
        // The local UDP port actually bound (useful with port 0); 0 for Steam.
        uint16_t BoundPort() const;

        struct Impl;

    private:
        std::unique_ptr<Impl> m_impl;
    };

    // The game's transport (one per process).
    bool Start(const Config& config);
    void Stop();
    State GetState();
    const char* StateText();
    bool SendReliable(uint16_t type, const void* data, size_t size);
    bool SendUnreliable(uint16_t type, const void* data, size_t size);
    bool Receive(uint16_t& type, std::vector<uint8_t>& payload);
    float RttMs();
    uint32_t PacketsLost();
    uint32_t ConnectionCount();
}
