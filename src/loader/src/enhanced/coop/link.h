#pragma once

// The datagram link under the co-op connection (no Windows dependency): something that sends and
// receives unreliable datagrams of up to kMaxPacketSize bytes to and from addressed peers. The
// handshake and the reliable/unreliable channels (endpoint.h, reliable.h) run on top of any link:
//   UDP     (transport.cpp)  address = IPv4 + port
//   Steam   (steam_link.cpp) address = SteamID64, via ISteamNetworkingMessages or ISteamNetworking
//   memory  (the tests)      address = whatever the test assigns
//
// A link is used from one thread only (the network thread).

#include <cstddef>
#include <cstdint>

namespace enhanced::coop::net
{
    struct LinkAddress
    {
        uint64_t host = 0; // UDP: IPv4 in network order; Steam: SteamID64
        uint32_t port = 0; // UDP: port in host order; Steam: 0

        bool operator==(const LinkAddress& o) const { return host == o.host && port == o.port; }
        bool operator!=(const LinkAddress& o) const { return !(*this == o); }
        // Same machine / account (a restarted game comes back from another UDP port).
        bool SameHost(const LinkAddress& o) const { return host == o.host; }
    };

    class IDatagramLink
    {
    public:
        virtual ~IDatagramLink() = default;

        // Called every tick before Receive: the link's own work (Steam: find the interfaces once the
        // game has initialised Steam, accept session requests).
        virtual void Update(uint64_t /*nowMs*/) {}
        // The next received datagram, or false when there is none. `size` is set to its length; a
        // datagram larger than `capacity` is dropped.
        virtual bool Receive(LinkAddress& from, uint8_t* buffer, size_t capacity, size_t& size) = 0;
        // Sends one datagram (fire and forget).
        virtual void Send(const LinkAddress& to, const uint8_t* data, size_t size) = 0;
        // Guest: the host's address, or false while it is not known yet (retried every tick; the
        // link logs why and rate-limits its own retries).
        virtual bool ResolvePeer(uint64_t nowMs, LinkAddress& out) = 0;
        // A printable address for the logs.
        virtual void Format(const LinkAddress& address, char* out, size_t size) const = 0;
        // The connection with `peer` started / ended (Steam: keep its session, close it).
        virtual void OnConnected(const LinkAddress& /*peer*/) {}
        virtual void OnDisconnected(const LinkAddress& /*peer*/) {}
        // A Windows event handle that is signalled when a datagram arrives, so the network thread
        // can wake at once; null to just poll every tick.
        virtual void* WaitHandle() const { return nullptr; }
    };
}
