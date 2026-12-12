#pragma once

// Co-op transport: UDP to a direct IP:port (LAN, localhost, or a forwarded port), with the
// reliable and unreliable channels of reliable.h. A background thread owns the socket; the game
// thread only touches queues, so Send/Receive never block on the network.
//
// The host listens; the guest sends Hello every 250 ms until the host answers. The host refuses a
// guest with another protocol version, exe build, loader version or mods hash (both sides log
// why), or when it already has a guest. After a timeout or disconnect the state shows it for two
// seconds, then the host listens again and the guest tries to reconnect (a new connection:
// ConnectionCount goes up, so the game knows to resync).
//
// Transport is a class so a test can run a host and a guest in one process; the game uses the
// single instance behind the free functions at the bottom.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace biorand::coop::net
{
    struct Config
    {
        bool host = true;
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
        // Prefix for log lines, e.g. "coop" -> "coop: net: ...". Tests use "host" / "guest".
        char logTag[16] = "coop";
    };

    enum class State
    {
        Off,
        Listening,
        Connecting,
        Connected,
        Rejected,
        TimedOut,
        Disconnected,
    };

    const char* StateName(State s);

    class Transport
    {
    public:
        Transport();
        ~Transport();
        Transport(const Transport&) = delete;
        Transport& operator=(const Transport&) = delete;

        // Opens the socket and starts the network thread. False if the port can't be bound.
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
        // The local UDP port actually bound (useful with port 0).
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
