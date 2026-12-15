// Steam probe for co-op (Windows, 32-bit): which Steam networking interfaces the game's old
// steam_api.dll can reach, and whether they deliver a loopback packet to our own SteamID.
//
// Run it from a scratch folder holding a copy of the game's steam_api.dll and a steam_appid.txt
// with 339340, while the Steam client is running and logged in (Steam shows "playing" for a moment):
//
//   coop_steam_probe.exe [--send] [folder-with-steam_api.dll]
//
// Without --send it only looks the interfaces up and lists the sockets this process has open
// (lookups open none). --send also sends a packet to our own SteamID over ISteamNetworking005 and
// ISteamNetworkingMessages002: that starts Steam's relay/ICE code inside this process, which opens
// UDP sockets on all interfaces, so Windows Firewall may ask about the probe. Run it only when
// someone can answer that prompt.
//
// It never prints the account's SteamID or name, only whether they are valid. Exit code 0 when
// SteamAPI_Init worked (the individual results are in the output).

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include "enhanced/coop/steam_abi.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace enhanced::coop::steam;

namespace
{
    HMODULE g_api;

    template <typename Fn>
    Fn Export(const char* name)
    {
        return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(g_api, name)));
    }

    // Logs every callback of one id that the old steam_api.dll dispatches from SteamAPI_RunCallbacks.
    class LogCallback : public CallbackBase
    {
    public:
        LogCallback(const char* name, int size) : m_name(name), m_size(size) {}
        void RunCallResult(void* param, bool, uint64_t) override { RunCallback(param); }
        void RunCallback(void* param) override
        {
            count++;
            uint64_t id = 0;
            if (param != nullptr)
                std::memcpy(&id, static_cast<uint8_t*>(param) + (callbackId == kMessagesSessionRequestCallback ? 8 : 0), 8);
            std::printf("  callback %d (%s) fired, peer is %s\n", callbackId, m_name,
                        id == g_self ? "ourselves" : IsIndividualSteamId(id) ? "another account" : "?");
        }
        int GetCallbackSizeBytes() override { return m_size; }

        int count = 0;
        static uint64_t g_self;

    private:
        const char* m_name;
        int m_size;
    };
    uint64_t LogCallback::g_self = 0;

    int g_fnRequests;
    void OnSessionRequest(const SteamNetworkingIdentity* request)
    {
        g_fnRequests++;
        std::printf("  function-pointer MessagesSessionRequest fired (peer is %s)\n",
                    request != nullptr && request->steamId64 == LogCallback::g_self ? "ourselves" : "another account");
    }

    // This process's UDP and TCP endpoints (to see whether Steam opened sockets in-process).
    void ListSockets(const char* when)
    {
        DWORD pid = GetCurrentProcessId();
        int count = 0;
        std::printf("\nsockets of this process %s:\n", when);
        ULONG size = 0;
        GetExtendedUdpTable(nullptr, &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0);
        std::vector<uint8_t> buf(size + 4096);
        size = static_cast<ULONG>(buf.size());
        if (GetExtendedUdpTable(buf.data(), &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0) == NO_ERROR)
        {
            auto table = reinterpret_cast<MIB_UDPTABLE_OWNER_PID*>(buf.data());
            for (DWORD i = 0; i < table->dwNumEntries; i++)
            {
                const auto& row = table->table[i];
                if (row.dwOwningPid != pid)
                    continue;
                in_addr a;
                a.S_un.S_addr = row.dwLocalAddr;
                char ip[INET_ADDRSTRLEN] = "?";
                inet_ntop(AF_INET, &a, ip, sizeof(ip));
                std::printf("  UDP %s:%u\n", ip, static_cast<unsigned>(ntohs(static_cast<u_short>(row.dwLocalPort))));
                count++;
            }
        }
        size = 0;
        GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0);
        buf.assign(size + 4096, 0);
        size = static_cast<ULONG>(buf.size());
        if (GetExtendedTcpTable(buf.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0) == NO_ERROR)
        {
            auto table = reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(buf.data());
            for (DWORD i = 0; i < table->dwNumEntries; i++)
            {
                const auto& row = table->table[i];
                if (row.dwOwningPid != pid)
                    continue;
                in_addr a;
                a.S_un.S_addr = row.dwLocalAddr;
                char ip[INET_ADDRSTRLEN] = "?";
                inet_ntop(AF_INET, &a, ip, sizeof(ip));
                std::printf("  TCP %s:%u state %lu\n", ip, static_cast<unsigned>(ntohs(static_cast<u_short>(row.dwLocalPort))),
                            row.dwState);
                count++;
            }
        }
        if (count == 0)
            std::printf("  none\n");
    }

    void Pump(SteamApiRunCallbacksFn runCallbacks, ISteamNetworkingSocketsRunCallbacks* sockets, DWORD ms)
    {
        runCallbacks();
        if (sockets != nullptr)
            sockets->RunCallbacks();
        Sleep(ms);
    }
}

int wmain(int argc, wchar_t** argv)
{
    std::wstring dir;
    bool send = false;
    for (int i = 1; i < argc; i++)
    {
        if (std::wstring(argv[i]) == L"--send")
            send = true;
        else
            dir = argv[i];
    }
    if (dir.empty())
    {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        dir = self;
        dir = dir.substr(0, dir.find_last_of(L"\\/"));
    }
    SetCurrentDirectoryW(dir.c_str()); // SteamAPI_Init reads steam_appid.txt from the current folder
    std::wstring dll = dir + L"\\steam_api.dll";
    g_api = LoadLibraryW(dll.c_str());
    if (g_api == nullptr)
    {
        std::printf("could not load %ls (%lu)\n", dll.c_str(), GetLastError());
        return 2;
    }

    auto init = Export<SteamApiInitFn>("SteamAPI_Init");
    auto shutdown = Export<SteamApiShutdownFn>("SteamAPI_Shutdown");
    auto runCallbacks = Export<SteamApiRunCallbacksFn>("SteamAPI_RunCallbacks");
    auto getUser = Export<GetHSteamUserFn>("SteamAPI_GetHSteamUser");
    auto getPipe = Export<GetHSteamPipeFn>("SteamAPI_GetHSteamPipe");
    auto steamClient = Export<GetInterfaceFn>("SteamClient");
    auto steamUser = Export<GetInterfaceFn>("SteamUser");
    auto steamNetworking = Export<GetInterfaceFn>("SteamNetworking");
    auto registerCallback = Export<RegisterCallbackFn>("SteamAPI_RegisterCallback");
    auto unregisterCallback = Export<UnregisterCallbackFn>("SteamAPI_UnregisterCallback");
    if (!init || !shutdown || !runCallbacks || !getUser || !getPipe || !steamClient || !steamUser || !steamNetworking ||
        !registerCallback || !unregisterCallback)
    {
        std::printf("steam_api.dll lacks an expected export\n");
        return 2;
    }

    std::printf("SteamAPI_GetHSteamUser before init: %d\n", getUser());
    bool ok = init();
    std::printf("SteamAPI_Init: %s\n", ok ? "ok" : "FAILED (is Steam running and logged in? steam_appid.txt?)");
    if (!ok)
        return 1;
    HSteamUser user = getUser();
    HSteamPipe pipe = getPipe();
    std::printf("HSteamUser %d, HSteamPipe %d\n", user, pipe);

    auto isteamUser = static_cast<ISteamUser017*>(steamUser());
    uint64_t self = 0;
    if (isteamUser != nullptr)
        isteamUser->GetSteamID(&self);
    LogCallback::g_self = self;
    std::printf("SteamUser017: logged on %s, own SteamID %s\n", isteamUser && isteamUser->BLoggedOn() ? "yes" : "no",
                IsIndividualSteamId(self) ? "valid (individual account)" : "INVALID");

    // Interfaces by name through the client.
    auto client = static_cast<ISteamClient014*>(steamClient());
    const char* names[] = {
        "SteamNetworkingMessages002", "SteamNetworkingMessages003", "SteamNetworkingSockets012",
        "SteamNetworkingSockets013",  "SteamNetworkingSockets009",  "SteamNetworkingSockets008",
        "SteamNetworkingUtils004",    "SteamNetworkingUtils003",    "SteamNetworking005",
        "SteamNetworking006",         "SteamMatchMaking009",        "SteamUser017",
    };
    void* found[sizeof(names) / sizeof(names[0])] = {};
    std::printf("\nGetISteamGenericInterface (SteamClient014 vtable +0x30):\n");
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    {
        found[i] = client->GetISteamGenericInterface(user, pipe, names[i]);
        std::printf("  %-28s %s\n", names[i], found[i] ? "returned an interface" : "null");
    }
    auto messages = static_cast<ISteamNetworkingMessages002*>(found[0]);
    auto sockets = static_cast<ISteamNetworkingSocketsRunCallbacks*>(found[2]);
    auto utils = static_cast<ISteamNetworkingUtils004*>(found[6]);
    ListSockets("after SteamAPI_Init and the lookups");

    // Callbacks the old dll dispatches (to see which ones a loopback session posts).
    LogCallback p2pRequest("P2PSessionRequest_t", 8);
    LogCallback p2pFail("P2PSessionConnectFail_t", 9);
    LogCallback msgRequest("SteamNetworkingMessagesSessionRequest_t", 136);
    LogCallback msgFail("SteamNetworkingMessagesSessionFailed_t", 0x1C8);
    struct
    {
        LogCallback* cb;
        int id;
    } regs[] = {{&p2pRequest, kP2PSessionRequestCallback}, {&p2pFail, kP2PSessionConnectFailCallback},
                {&msgRequest, kMessagesSessionRequestCallback}, {&msgFail, kMessagesSessionFailedCallback}};
    for (auto& r : regs)
    {
        r.cb->callbackFlags |= kCallbackFlagsRegistered;
        r.cb->callbackId = r.id;
        registerCallback(r.cb, r.id);
    }

    if (utils != nullptr)
    {
        MessagesSessionRequestFn fn = &OnSessionRequest;
        bool set = utils->SetConfigValue(kConfigCallbackMessagesSessionRequest, kConfigScopeGlobal, 0, kConfigTypePtr, &fn);
        std::printf("\nSteamNetworkingUtils004::SetConfigValue(Callback_MessagesSessionRequest): %s\n", set ? "ok" : "FAILED");
        ListSockets("after SetConfigValue");
    }

    if (!send)
        std::printf("\nno --send: skipping the loopback tests\n");
    else
    {
        if (utils != nullptr)
            utils->CheckPingDataUpToDate(1e10f); // InitRelayNetworkAccess
        // ISteamNetworking005 loopback.
        const int channel = 7;
        auto net = static_cast<ISteamNetworking005*>(steamNetworking());
        std::printf("\nISteamNetworking005 (SteamNetworking() export %s):\n", net ? "ok" : "null");
        if (net != nullptr && IsIndividualSteamId(self))
        {
            const char text[] = "re0-enhanced-probe-p2p";
            bool sent = net->SendP2PPacket(self, text, sizeof(text), kP2PSendUnreliable, channel);
            std::printf("  SendP2PPacket to self: %s\n", sent ? "true" : "false");
            bool got = false;
            for (int i = 0; i < 300 && !got; i++)
            {
                uint32_t size = 0;
                while (net->IsP2PPacketAvailable(&size, channel))
                {
                    char buf[1200] = {};
                    uint64_t from = 0;
                    uint32_t n = 0;
                    if (net->ReadP2PPacket(buf, sizeof(buf), &n, &from, channel))
                    {
                        got = n == sizeof(text) && std::memcmp(buf, text, n) == 0;
                        std::printf("  ReadP2PPacket: %u bytes from %s after ~%d ms, %s\n", n,
                                    from == self ? "ourselves" : "someone else", i * 10, got ? "content matches" : "MISMATCH");
                    }
                }
                Pump(runCallbacks, nullptr, 10);
            }
            if (!got)
            {
                std::printf("  nothing received in 3 s; AcceptP2PSessionWithUser(self) = %s, retrying\n",
                            net->AcceptP2PSessionWithUser(self) ? "true" : "false");
                net->SendP2PPacket(self, text, sizeof(text), kP2PSendUnreliable, channel);
                for (int i = 0; i < 300 && !got; i++)
                {
                    uint32_t size = 0;
                    char buf[1200];
                    uint64_t from = 0;
                    uint32_t n = 0;
                    if (net->IsP2PPacketAvailable(&size, channel) && net->ReadP2PPacket(buf, sizeof(buf), &n, &from, channel))
                    {
                        got = true;
                        std::printf("  ReadP2PPacket after accept: %u bytes after ~%d ms\n", n, i * 10);
                    }
                    Pump(runCallbacks, nullptr, 10);
                }
                if (!got)
                    std::printf("  still nothing\n");
            }
            net->CloseP2PSessionWithUser(self);
        }

        // ISteamNetworkingMessages002 loopback.
        std::printf("\nISteamNetworkingMessages002:\n");
        if (messages != nullptr && IsIndividualSteamId(self))
        {
            auto me = SteamNetworkingIdentity::FromSteamId(self);
            const char text[] = "re0-enhanced-probe-messages";
            int result = messages->SendMessageToUser(me, text, sizeof(text),
                                                     kSendUnreliable | kSendNoNagle | kSendAutoRestartBrokenSession, channel);
            std::printf("  SendMessageToUser to self: EResult %d%s\n", result, result == kResultOK ? " (OK)" : "");
            bool got = false;
            for (int i = 0; i < 1000 && !got; i++)
            {
                SteamNetworkingMessage* msgs[8] = {};
                int n = messages->ReceiveMessagesOnChannel(channel, msgs, 8);
                for (int k = 0; k < n; k++)
                {
                    bool match = msgs[k]->size == static_cast<int>(sizeof(text)) && std::memcmp(msgs[k]->data, text, sizeof(text)) == 0;
                    got = got || match;
                    std::printf("  ReceiveMessagesOnChannel: %d bytes from %s on channel %d after ~%d ms, %s\n", msgs[k]->size,
                                msgs[k]->peer.steamId64 == self ? "ourselves" : "someone else", msgs[k]->channel, i * 10,
                                match ? "content matches" : "MISMATCH");
                    msgs[k]->release(msgs[k]);
                }
                if (i % 100 == 99 && !got)
                {
                    result = messages->SendMessageToUser(me, text, sizeof(text),
                                                         kSendUnreliable | kSendNoNagle | kSendAutoRestartBrokenSession, channel);
                    std::printf("  (resend after %d ms: EResult %d)\n", (i + 1) * 10, result);
                }
                Pump(runCallbacks, sockets, 10);
            }
            if (!got)
                std::printf("  nothing received in 10 s\n");
            unsigned char info[2048] = {};
            unsigned char quick[2048] = {};
            int state = messages->GetSessionConnectionInfo(me, info, quick);
            std::printf("  GetSessionConnectionInfo(self): connection state %d\n", state);
            std::printf("  CloseSessionWithUser(self): %s\n", messages->CloseSessionWithUser(me) ? "true" : "false");
        }
        else if (messages == nullptr)
            std::printf("  not available\n");

        ListSockets("after the loopback tests");
    }

    for (int i = 0; i < 20; i++)
        Pump(runCallbacks, sockets, 10);
    std::printf("\ncallbacks seen: P2PSessionRequest %d, P2PSessionConnectFail %d, MessagesSessionRequest %d, "
                "MessagesSessionFailed %d; function-pointer MessagesSessionRequest %d\n",
                p2pRequest.count, p2pFail.count, msgRequest.count, msgFail.count, g_fnRequests);
    for (auto& r : regs)
        unregisterCallback(r.cb);
    shutdown();
    std::printf("SteamAPI_Shutdown done\n");
    return 0;
}
