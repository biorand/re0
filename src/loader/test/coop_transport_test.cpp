// Co-op UDP transport: a host and a guest in one process on 127.0.0.1 (Windows only).

#include <winsock2.h>

#include "enhanced/coop/net_format.h"
#include "enhanced/coop/transport.h"
#include "enhanced/log.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;

    void Check(bool cond, const char* expr, int line)
    {
        if (!cond)
        {
            std::fprintf(stderr, "FAIL (line %d): %s\n", line, expr);
            ++g_failures;
        }
    }
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

using namespace enhanced::coop::net;

namespace
{
    std::vector<uint8_t> Pattern(size_t size, uint32_t seed)
    {
        std::vector<uint8_t> v(size);
        uint32_t x = seed * 2654435761u + 1;
        for (auto& b : v)
        {
            x = x * 1664525u + 1013904223u;
            b = static_cast<uint8_t>(x >> 24);
        }
        return v;
    }

    Config MakeConfig(bool host, uint16_t port, const char* tag)
    {
        Config c;
        c.host = host;
        c.port = port;
        JoinText(c.peerHost, sizeof(c.peerHost), "127.0.0.1");
        JoinText(c.playerName, sizeof(c.playerName), host ? "Host player" : "Guest player");
        JoinText(c.exeBuild, sizeof(c.exeBuild), "MasterRelease Jan 28 2025");
        JoinText(c.loaderVersion, sizeof(c.loaderVersion), "test");
        c.modsHash = 0xABCDEF;
        c.timeoutMs = 2000;
        JoinText(c.bindAddress, sizeof(c.bindAddress), "127.0.0.1");
        JoinText(c.logTag, sizeof(c.logTag), tag);
        return c;
    }

    template <typename Pred>
    bool WaitFor(Pred pred, DWORD timeoutMs)
    {
        ULONGLONG end = GetTickCount64() + timeoutMs;
        while (GetTickCount64() < end)
        {
            if (pred())
                return true;
            Sleep(2);
        }
        return pred();
    }

    // Every socket in this test is bound to 127.0.0.1 (as is the transport by default): a socket
    // bound to all interfaces makes Windows Firewall ask the user, and sendto on an unbound socket
    // binds it to all interfaces.
    SOCKET LoopbackSocket(uint16_t port = 0)
    {
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons(port);
        if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0)
        {
            closesocket(s);
            return INVALID_SOCKET;
        }
        return s;
    }

    // A free UDP port (bind to 0 and read it back). The test then binds the host to it.
    uint16_t FreePort()
    {
        SOCKET s = LoopbackSocket();
        sockaddr_in a{};
        int len = sizeof(a);
        getsockname(s, reinterpret_cast<sockaddr*>(&a), &len);
        closesocket(s);
        return ntohs(a.sin_port);
    }
}

// Connect, exchange reliable and unreliable messages both ways and a 114 KB snapshot.
void TestExchange(uint16_t port)
{
    Transport host, guest;
    // The guest starts first: it keeps sending Hello until the host is up.
    CHECK(guest.Start(MakeConfig(false, port, "guest")));
    CHECK(guest.GetState() == State::Connecting);
    Sleep(300);
    CHECK(host.Start(MakeConfig(true, port, "host")));
    CHECK(host.BoundPort() == port);
    CHECK(WaitFor([&] { return host.GetState() == State::Connected && guest.GetState() == State::Connected; }, 3000));
    CHECK(host.PeerName() == "Guest player");
    CHECK(guest.PeerName() == "Host player");
    CHECK(host.ConnectionCount() == 1 && guest.ConnectionCount() == 1);
    CHECK(std::strcmp(host.StateText(), "connected") == 0);

    // Reserved types and oversize messages are refused.
    uint8_t one = 1;
    CHECK(!host.SendReliable(0x01, &one, 1));
    std::vector<uint8_t> tooBig(kMaxUnreliableSize + 1);
    CHECK(!host.SendUnreliable(0x100, tooBig.data(), tooBig.size()));

    auto snapshot = Pattern(0x1C850, 1);
    for (uint32_t i = 0; i < 50; i++)
    {
        auto p = Pattern(10 + i, i);
        CHECK(host.SendReliable(0x100, p.data(), p.size()));
        CHECK(guest.SendReliable(0x101, p.data(), p.size()));
        if (i == 25)
            CHECK(host.SendReliable(0x102, snapshot.data(), snapshot.size()));
        uint32_t frame = i;
        CHECK(host.SendUnreliable(0x110, &frame, sizeof(frame)));
        Sleep(1);
    }

    std::vector<std::vector<uint8_t>> atGuest, atHost;
    std::vector<uint16_t> guestTypes, hostTypes;
    int unreliableAtGuest = 0;
    int snapshotAt = -1;
    WaitFor(
        [&] {
            uint16_t type;
            std::vector<uint8_t> payload;
            while (guest.Receive(type, payload))
            {
                if (type == 0x110)
                    unreliableAtGuest++;
                else
                {
                    if (type == 0x102)
                        snapshotAt = static_cast<int>(atGuest.size());
                    atGuest.push_back(payload);
                    guestTypes.push_back(type);
                }
            }
            while (host.Receive(type, payload))
            {
                atHost.push_back(payload);
                hostTypes.push_back(type);
            }
            return atGuest.size() == 51 && atHost.size() == 50;
        },
        5000);
    CHECK(atGuest.size() == 51);
    CHECK(atHost.size() == 50);
    // In order, intact; the snapshot is in its place in the reliable stream.
    CHECK(snapshotAt == 26);
    for (size_t i = 0, n = 0; i < atGuest.size(); i++)
    {
        if (static_cast<int>(i) == snapshotAt)
        {
            CHECK(atGuest[i] == snapshot);
            continue;
        }
        CHECK(guestTypes[i] == 0x100);
        CHECK(atGuest[i] == Pattern(10 + n, static_cast<uint32_t>(n)));
        n++;
    }
    for (size_t i = 0; i < atHost.size(); i++)
    {
        CHECK(hostTypes[i] == 0x101);
        CHECK(atHost[i] == Pattern(10 + i, static_cast<uint32_t>(i)));
    }
    CHECK(unreliableAtGuest > 0); // loopback rarely drops, but unreliable makes no promise
    // Loopback: well under a millisecond, so the 1 ms clock may well measure 0.
    CHECK(host.RttMs() < 50 && guest.RttMs() < 50);
    Sleep(2000); // keepalives only, so the smoothed RTT forgets the transfer
    std::printf("exchange: rtt host %.2f ms, guest %.2f ms, lost %u/%u, %d/50 unreliable\n",
                static_cast<double>(host.RttMs()), static_cast<double>(guest.RttMs()), host.PacketsLost(),
                guest.PacketsLost(), unreliableAtGuest);

    // The guest leaves: the host sees it at once (Disconnect), then listens again.
    guest.Stop();
    CHECK(guest.GetState() == State::Off);
    CHECK(WaitFor([&] { return host.GetState() == State::Disconnected; }, 2000));
    CHECK(!host.SendReliable(0x100, &one, 1));
    CHECK(WaitFor([&] { return host.GetState() == State::Listening; }, 4000));

    // Reconnect: a new connection.
    CHECK(guest.Start(MakeConfig(false, port, "guest")));
    CHECK(WaitFor([&] { return host.GetState() == State::Connected && guest.GetState() == State::Connected; }, 3000));
    CHECK(host.ConnectionCount() == 2);
    CHECK(guest.SendReliable(0x105, &one, 1));
    uint16_t type = 0;
    std::vector<uint8_t> payload;
    CHECK(WaitFor([&] { return host.Receive(type, payload); }, 2000));
    CHECK(type == 0x105 && payload.size() == 1);

    // The host quits: Stop tells the guest (TestTimeout covers a host that goes silent).
    host.Stop();
    CHECK(WaitFor([&] { return guest.GetState() == State::Disconnected; }, 2000));
    // The guest then tries to connect again by itself.
    CHECK(WaitFor([&] { return guest.GetState() == State::Connecting; }, 4000));
    guest.Stop();
}

// A guest whose peer stops answering times out.
void TestTimeout(uint16_t port)
{
    // A plain socket plays the host: it accepts the Hello and then goes silent.
    Transport guest;
    SOCKET fake = LoopbackSocket(port);
    CHECK(fake != INVALID_SOCKET);
    DWORD timeout = 3000;
    setsockopt(fake, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));

    CHECK(guest.Start(MakeConfig(false, port, "guest")));
    uint8_t buf[2048];
    sockaddr_in from{};
    int fromLen = sizeof(from);
    int n = recvfrom(fake, reinterpret_cast<char*>(buf), sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
    CHECK(n > 0);
    if (n > 0)
    {
        Reader r(buf, static_cast<size_t>(n));
        PacketHeader h;
        CHECK(ReadHeader(r, h) && h.kind == PacketKind::Hello);
        uint8_t out[256];
        Writer w(out, sizeof(out));
        PacketHeader rh;
        rh.kind = PacketKind::HelloReply;
        rh.session = h.session;
        rh.epoch = 0x5EED; // an accepting reply assigns the connection's epoch (protocol 2)
        WriteHeader(w, rh);
        HelloReply reply;
        reply.accepted = true;
        JoinText(reply.hostName, sizeof(reply.hostName), "Silent host");
        WriteHelloReply(w, reply);
        sendto(fake, reinterpret_cast<const char*>(out), static_cast<int>(w.Size()), 0,
               reinterpret_cast<const sockaddr*>(&from), sizeof(from));
    }
    CHECK(WaitFor([&] { return guest.GetState() == State::Connected; }, 2000));
    CHECK(guest.PeerName() == "Silent host");
    CHECK(WaitFor([&] { return guest.GetState() == State::TimedOut; }, 4000));
    guest.Stop();
    closesocket(fake);
}

// gameFrames: the game sees the connection change only at the end of a frame, gets the new
// connection's messages from the frame after, and never gets messages of an earlier connection;
// a message it queued for an earlier connection is not sent on a later one.
void TestGameFrames(uint16_t port)
{
    Transport host, guest;
    Config gc = MakeConfig(false, port, "guest");
    gc.gameFrames = true;
    CHECK(host.Start(MakeConfig(true, port, "host")));
    CHECK(guest.Start(gc));
    CHECK(WaitFor([&] { return host.GetState() == State::Connected; }, 3000));
    Sleep(100);
    CHECK(guest.GetState() != State::Connected); // no frame has ended yet
    uint8_t one = 1;
    CHECK(!guest.SendReliable(0x100, &one, 1));
    CHECK(host.SendReliable(0x100, &one, 1));
    Sleep(200);
    guest.EndFrame(); // frame 1 sees connection 1 (its glue resets)
    CHECK(guest.GetState() == State::Connected && guest.ConnectionCount() == 1);
    uint16_t type = 0;
    std::vector<uint8_t> payload;
    CHECK(!guest.Receive(type, payload));
    guest.EndFrame(); // frame 2 takes the messages
    CHECK(guest.Receive(type, payload) && type == 0x100 && payload.size() == 1);

    // The host drops the guest and the guest reconnects: a message the host sent on connection 1
    // and the guest's own message queued in a frame of connection 1 stay with connection 1.
    uint8_t two = 2;
    CHECK(host.SendReliable(0x101, &two, 1));
    Sleep(100);
    host.ResetConnection("test");
    CHECK(WaitFor([&] { return host.GetState() == State::Connected && host.ConnectionCount() == 2; }, 6000));
    CHECK(guest.SendReliable(0x102, &two, 1)); // this frame still works on connection 1
    Sleep(200);
    bool sawOld = false;
    while (guest.Receive(type, payload))
        sawOld = true; // 0x101 (connection 1) may still be handed out in connection 1's frames
    CHECK(WaitFor([&] {
        guest.EndFrame();
        return guest.GetState() == State::Connected && guest.ConnectionCount() == 2;
    }, 3000));
    CHECK(!guest.Receive(type, payload));
    uint8_t three = 3;
    CHECK(host.SendReliable(0x103, &three, 1));
    Sleep(200);
    guest.EndFrame();
    std::vector<uint16_t> types;
    while (guest.Receive(type, payload))
        types.push_back(type);
    CHECK(types.size() == 1 && types[0] == 0x103);
    Sleep(100);
    while (host.Receive(type, payload))
        CHECK(type != 0x102);
    (void)sawOld;
    guest.Stop();
    host.Stop();
}

// A mismatched guest is refused, with the reason on the guest's side.
void TestRejected(uint16_t port)
{
    Transport host, guest;
    Config hostConfig = MakeConfig(true, port, "host");
    hostConfig.timeoutMs = 10000;
    CHECK(host.Start(hostConfig));
    Config bad = MakeConfig(false, port, "guest");
    bad.modsHash = 0x123;
    CHECK(guest.Start(bad));
    CHECK(WaitFor([&] { return guest.GetState() == State::Rejected; }, 3000));
    CHECK(guest.RejectText().find("mods") != std::string::npos);
    CHECK(host.GetState() == State::Listening);
    CHECK(host.ConnectionCount() == 0);
    guest.Stop();

    Config exe = MakeConfig(false, port, "guest");
    JoinText(exe.exeBuild, sizeof(exe.exeBuild), "MasterRelease Feb 01 2024");
    CHECK(guest.Start(exe));
    CHECK(WaitFor([&] { return guest.GetState() == State::Rejected; }, 3000));
    CHECK(guest.RejectText().find("Feb 01 2024") != std::string::npos);
    guest.Stop();

    // A second guest while one is connected and active. From the same IP it might be the first
    // one's restarted game (review S6), so it is told to retry; it gives up once the first stays active.
    Transport first, second;
    CHECK(first.Start(MakeConfig(false, port, "guest1")));
    CHECK(WaitFor([&] { return first.GetState() == State::Connected; }, 3000));
    CHECK(second.Start(MakeConfig(false, port, "guest2")));
    Sleep(1000);
    CHECK(second.GetState() == State::Connecting);
    CHECK(WaitFor([&] { return second.GetState() == State::Rejected; }, 7000));
    CHECK(second.RejectText().find("active connection") != std::string::npos);
    CHECK(first.GetState() == State::Connected);
    CHECK(host.ConnectionCount() == 1);
    second.Stop();

    first.Stop();
    CHECK(WaitFor([&] { return host.GetState() == State::Disconnected; }, 2000));

    // A guest whose game crashed (no Disconnect, it just goes silent) comes back from the same IP
    // before the host's timeout: the new attempt replaces the old connection. A raw socket plays
    // the crashed guest: one Hello, then nothing.
    SOCKET crashed = LoopbackSocket();
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    to.sin_port = htons(port);
    uint8_t out[256];
    Writer w(out, sizeof(out));
    PacketHeader h;
    h.kind = PacketKind::Hello;
    h.session = 0x5EED;
    WriteHeader(w, h);
    Hello hello;
    JoinText(hello.exeBuild, sizeof(hello.exeBuild), "MasterRelease Jan 28 2025");
    JoinText(hello.loaderVersion, sizeof(hello.loaderVersion), "test");
    hello.modsHash = 0xABCDEF;
    JoinText(hello.playerName, sizeof(hello.playerName), "Crashed guest");
    WriteHello(w, hello);
    sendto(crashed, reinterpret_cast<const char*>(out), static_cast<int>(w.Size()), 0,
           reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    CHECK(WaitFor([&] { return host.GetState() == State::Connected && host.ConnectionCount() == 2; }, 2000));
    CHECK(host.PeerName() == "Crashed guest");
    Sleep(1700);
    CHECK(host.GetState() == State::Connected); // not timed out yet (10 s)
    Transport back;
    CHECK(back.Start(MakeConfig(false, port, "guest3")));
    CHECK(WaitFor([&] { return back.GetState() == State::Connected; }, 3000));
    CHECK(host.ConnectionCount() == 3);
    CHECK(host.PeerName() == "Guest player");
    closesocket(crashed);
    back.Stop();
    host.Stop();
}

int main()
{
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    enhanced::LogOpen(temp); // %TEMP%\enhanced.log has the transport's log lines
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    TestExchange(FreePort());
    TestTimeout(FreePort());
    TestRejected(FreePort());
    TestGameFrames(FreePort());

    WSACleanup();
    enhanced::LogClose();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s); see %%TEMP%%\\enhanced.log\n", g_failures);
        return 1;
    }
    std::printf("coop_transport_test: all passed\n");
    return 0;
}
