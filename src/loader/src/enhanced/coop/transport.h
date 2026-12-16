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
#include "impair.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace enhanced::coop::net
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
        // The game's frames (see GameView in inbox.h): GetState, ConnectionCount, Receive and the
        // sends use the state adopted by the last EndFrame, and a new connection's messages are
        // handed out from the second frame that sees it. Off (the tests): the latest state.
        bool gameFrames = false;
        // Debug: a bad network on purpose (impair.h; enhanced-debug.ini [coop] net_*). Zero = none.
        Impairment impair{};
        // #176: a session from a Steam invite: the player names come from Steam and stay out of the log.
        bool hideNames = false;
        // Host: the character the guest plays (the one the host doesn't control), sent in the HelloReply.
        Character guestCharacter = Character::Billy;
    };

    // Queue sizes and counters for the long-run log (any thread).
    struct TransportStats
    {
        size_t inboxCount = 0, inboxPeak = 0;   // network -> game thread
        size_t outboxCount = 0, outboxPeak = 0; // game thread -> network
        InboxStats inbox{};
        ImpairmentStats impair{};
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
        // Game thread: the next received message of the current connection, or false. Drain it
        // every frame. Messages of an earlier connection are never returned.
        bool Receive(uint16_t& type, std::vector<uint8_t>& payload);
        // Game thread, gameFrames: the end of a game frame (adopts the network's state).
        void EndFrame();
        // Any thread: ends the current connection (the peer is told; both sides reconnect, which
        // resyncs the game). For a queue that overflowed and can't drop a reliable message.
        void ResetConnection(const char* why);

        float RttMs() const;
        uint32_t PacketsLost() const;
        // Number of connections made so far (goes up on every connect and reconnect).
        uint32_t ConnectionCount() const;
        // The other player's name, and why the host refused us (guest, State::Rejected).
        std::string PeerName() const;
        std::string RejectText() const;
        // The last connection ended because the other player left on purpose (its game closed or ended the
        // session; endpoint.h kDisconnectLeaving), not a reset or a timeout. False again once connected.
        bool PeerLeft() const;
        // Guest: the character the host gave us in the HelloReply of the current (or last) connection.
        Character AssignedCharacter() const;
        // Host, any thread: the character the guest gets in later HelloReplies (a reconnect after a hold to swap).
        void SetGuestCharacter(Character c);
        // The local UDP port actually bound (useful with port 0); 0 for Steam.
        uint16_t BoundPort() const;

        // Debug (impair.h): change the simulated network at any time, cut the link both ways for
        // `ms` (the connection times out after timeoutMs, as if a cable was pulled), and read the
        // impairment's counters (copied from the network thread every tick).
        void SetImpairment(const Impairment& s);
        Impairment GetImpairment() const;
        void Blackhole(uint32_t ms);
        TransportStats GetStats() const;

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
    void EndFrame();
    void ResetConnection(const char* why);
    float RttMs();
    uint32_t PacketsLost();
    uint32_t ConnectionCount();
    // The other player's name from the handshake ("" when not connected).
    std::string PeerName();
    bool PeerLeft();
    Character AssignedCharacter();
    void SetGuestCharacter(Character c);
    void SetImpairment(const Impairment& s);
    Impairment GetImpairment();
    void Blackhole(uint32_t ms);
    TransportStats GetStats();

    // A game-side queue of received messages (glue): adds one, and when a reliable one first does
    // not fit (Inbox::Push says Overflow) resets the connection, once. `what` names the queue.
    inline void QueueBounded(Inbox& inbox, uint16_t type, bool reliable, const std::vector<uint8_t>& payload, const char* what)
    {
        Message m;
        m.type = type;
        m.reliable = reliable;
        m.epoch = 1; // a glue queue is cleared on every connection change
        m.payload = payload;
        uint32_t overflows = inbox.Stats().overflows;
        if (inbox.Push(std::move(m)) == InboxPush::Overflow && inbox.Stats().overflows != overflows)
        {
            char why[96];
            std::snprintf(why, sizeof(why), "the %s inbox is full (%zu messages)", what, inbox.Count());
            ResetConnection(why);
        }
    }
}
