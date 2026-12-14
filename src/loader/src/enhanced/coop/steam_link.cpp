// The Steam datagram link (steam_link.h).
//
// The game initialises Steam itself (SteamAPI_Init in its old steam_api.dll) and runs
// SteamAPI_RunCallbacks; the loader never initialises or shuts Steam down. The network thread polls
// until the game's Steam is up (SteamAPI_GetHSteamUser() != 0), then gets its interfaces:
//  * ISteamNetworkingMessages002 through ISteamClient::GetISteamGenericInterface (the Steam client
//    serves it although this steam_api.dll predates it; checked with coop_steam_probe), with
//    ISteamNetworkingUtils004 (relay start-up, the session-request callback) and
//    ISteamNetworkingSockets012 (RunCallbacks for that callback);
//  * or, when that fails or steam_api=p2p, the old ISteamNetworking005 P2P API (SteamNetworking()).
// Both carry unreliable datagrams of up to 1200 bytes, relayed by Steam when there is no direct
// route; the reliable channel of reliable.h runs on top, as over UDP.
//
// Sessions: Steam drops packets from a user until the receiver accepts a session with them (or
// sends to them first). With a known peer (peer_steamid, required for the guest, optional for the
// host) the link just calls Accept*SessionWithUser(peer) every 250 ms; that needs no callbacks.
// A host without peer_steamid learns who is calling from the session-request callbacks: the
// SteamNetworkingMessages function-pointer callback (SetConfigValue, called from our
// RunCallbacks), plus the steam_api.dll callbacks P2PSessionRequest_t / SteamNetworking-
// MessagesSessionRequest_t, registered from the game thread (SteamGameThreadTick).

#include <windows.h>

#include "steam_link.h"

#include "invite.h"
#include "steam_abi.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

namespace enhanced::coop::net
{
    namespace
    {
        using namespace enhanced::coop::steam;

        // SteamIDs never go into the log (#176): a short tag stable within a run.
        struct Tag
        {
            char text[8];
            explicit Tag(uint64_t id) { invite::RedactId(id, text); }
        };

        constexpr uint64_t kInitRetryMs = 500;
        constexpr uint64_t kAcceptIntervalMs = 250;
        constexpr int kSendFlags = kSendUnreliable | kSendNoNagle | kSendAutoRestartBrokenSession;

        // SteamIDs that asked for a session (filled by the callbacks, drained by the network thread).
        SRWLOCK g_requestLock = SRWLOCK_INIT;
        std::vector<uint64_t> g_requests;
        // Set by a host link without peer_steamid: SteamGameThreadTick registers the callbacks.
        std::atomic<bool> g_wantCallbacks{false};
        // SteamShutdown ran: the game shuts Steam down now, its interfaces are about to be freed (M19: the
        // network thread's RunCallbacks after it jumped through a freed vtable on every close).
        std::atomic<bool> g_steamDown{false};

        void PushRequest(uint64_t id)
        {
            AcquireSRWLockExclusive(&g_requestLock);
            if (g_requests.size() < 64)
                g_requests.push_back(id);
            ReleaseSRWLockExclusive(&g_requestLock);
        }

        void OnMessagesSessionRequest(const SteamNetworkingIdentity* request)
        {
            if (request != nullptr && request->type == kIdentityTypeSteamId)
                PushRequest(request->steamId64);
        }

        // A steam_api.dll callback that queues the SteamID at `offset` of its parameter.
        class RequestCallback : public CallbackBase
        {
        public:
            RequestCallback(int size, int offset) : m_size(size), m_offset(offset) {}
            void RunCallResult(void* param, bool, uint64_t) override { RunCallback(param); }
            void RunCallback(void* param) override
            {
                if (param == nullptr)
                    return;
                uint64_t id = 0;
                std::memcpy(&id, static_cast<const uint8_t*>(param) + m_offset, sizeof(id));
                PushRequest(id);
            }
            int GetCallbackSizeBytes() override { return m_size; }

        private:
            int m_size;
            int m_offset;
        };

        // Never freed: steam_api.dll may hold them until the process exits.
        RequestCallback* g_p2pRequest;
        RequestCallback* g_messagesRequest;

        class SteamLink : public IDatagramLink
        {
        public:
            using LogFn = Endpoint::LogFn;

            SteamLink(const Config& config, LogFn log) : m_config(config), m_log(std::move(log)) {}

            ~SteamLink() override
            {
                g_wantCallbacks.store(false);
                if (m_peer != 0)
                    CloseSession(m_peer);
                DropPending();
            }

            void Update(uint64_t now) override
            {
                if (g_steamDown.load())
                    return;
                if (!m_ready)
                {
                    if (!m_failed && now >= m_nextInit)
                    {
                        m_nextInit = now + kInitRetryMs;
                        TryInit();
                    }
                    return;
                }
                if (m_sockets != nullptr)
                    m_sockets->RunCallbacks(); // the function-pointer session-request callback
                if (m_config.peerSteamId != 0 && now >= m_nextAccept)
                {
                    m_nextAccept = now + kAcceptIntervalMs;
                    Accept(m_config.peerSteamId);
                }
                std::vector<uint64_t> requests;
                AcquireSRWLockExclusive(&g_requestLock);
                requests.swap(g_requests);
                ReleaseSRWLockExclusive(&g_requestLock);
                for (uint64_t id : requests)
                {
                    bool allowed = m_config.host && (m_config.peerSteamId == 0 || id == m_config.peerSteamId);
                    if (allowed)
                        Accept(id);
                    if (id != m_lastRequestLogged)
                    {
                        m_lastRequestLogged = id;
                        Log("steam: session request from %s: %s", Tag(id).text,
                            allowed ? "accepted" : "ignored (not peer_steamid)");
                    }
                }
            }

            bool Receive(LinkAddress& from, uint8_t* buffer, size_t capacity, size_t& size) override
            {
                if (!m_ready || g_steamDown.load())
                    return false;
                if (m_messages != nullptr)
                {
                    for (;;)
                    {
                        if (m_pendingIndex >= m_pendingCount)
                        {
                            m_pendingIndex = 0;
                            m_pendingCount = m_messages->ReceiveMessagesOnChannel(m_config.steamChannel, m_pending,
                                                                                   static_cast<int>(kPendingMax));
                            if (m_pendingCount <= 0)
                            {
                                m_pendingCount = 0;
                                return false;
                            }
                        }
                        SteamNetworkingMessage* msg = m_pending[m_pendingIndex++];
                        bool ok = msg->peer.type == kIdentityTypeSteamId && msg->size >= 0 &&
                                  static_cast<size_t>(msg->size) <= capacity;
                        if (ok)
                        {
                            from.host = msg->peer.steamId64;
                            from.port = 0;
                            size = static_cast<size_t>(msg->size);
                            std::memcpy(buffer, msg->data, size);
                        }
                        msg->release(msg);
                        if (ok)
                            return true;
                    }
                }
                uint32_t available = 0;
                while (m_p2p->IsP2PPacketAvailable(&available, m_config.steamChannel))
                {
                    uint8_t big[4096];
                    bool fits = available <= capacity;
                    uint32_t n = 0;
                    uint64_t id = 0;
                    if (!m_p2p->ReadP2PPacket(fits ? buffer : big, fits ? static_cast<uint32_t>(capacity) : sizeof(big), &n,
                                              &id, m_config.steamChannel))
                        return false;
                    if (fits && n <= capacity)
                    {
                        from.host = id;
                        from.port = 0;
                        size = n;
                        return true;
                    }
                }
                return false;
            }

            void Send(const LinkAddress& to, const uint8_t* data, size_t size) override
            {
                if (!m_ready || to.host == 0 || g_steamDown.load())
                    return;
                bool ok;
                int result = kResultOK;
                if (m_messages != nullptr)
                {
                    result = m_messages->SendMessageToUser(SteamNetworkingIdentity::FromSteamId(to.host), data,
                                                           static_cast<uint32_t>(size), kSendFlags, m_config.steamChannel);
                    ok = result == kResultOK;
                }
                else
                {
                    ok = m_p2p->SendP2PPacket(to.host, data, static_cast<uint32_t>(size), kP2PSendUnreliable,
                                              m_config.steamChannel);
                }
                if (!ok && m_sendErrors++ % 1000 == 0)
                    Log("steam: send to %s failed (EResult %d; %u failures so far)", Tag(to.host).text, result,
                        static_cast<unsigned>(m_sendErrors));
            }

            bool ResolvePeer(uint64_t, LinkAddress& out) override
            {
                if (!m_ready)
                    return false;
                out.host = m_config.peerSteamId;
                out.port = 0;
                return true;
            }

            void Format(const LinkAddress& address, char* out, size_t size) const override
            {
                std::snprintf(out, size, "steam:%s", Tag(address.host).text);
            }

            void OnConnected(const LinkAddress& peer) override
            {
                m_peer = peer.host;
                Accept(peer.host);
            }

            void OnDisconnected(const LinkAddress& peer) override
            {
                if (peer.host == m_peer)
                    m_peer = 0;
            }

        private:
            static constexpr size_t kPendingMax = 32;

            Config m_config;
            LogFn m_log;
            bool m_ready = false;
            bool m_failed = false;
            bool m_waitLogged = false;
            uint64_t m_nextInit = 0;
            uint64_t m_nextAccept = 0;
            uint64_t m_self = 0;
            uint64_t m_peer = 0; // connected peer
            uint64_t m_lastRequestLogged = 0;
            uint32_t m_sendErrors = 0;
            ISteamNetworkingMessages002* m_messages = nullptr;
            ISteamNetworkingSocketsRunCallbacks* m_sockets = nullptr;
            ISteamNetworking005* m_p2p = nullptr;
            SteamNetworkingMessage* m_pending[kPendingMax] = {};
            int m_pendingCount = 0;
            int m_pendingIndex = 0;

            void Log(const char* fmt, ...)
            {
                char line[512];
                va_list args;
                va_start(args, fmt);
                std::vsnprintf(line, sizeof(line), fmt, args);
                va_end(args);
                m_log(line);
            }

            void DropPending()
            {
                if (g_steamDown.load())
                {
                    m_pendingIndex = m_pendingCount = 0; // Steam frees them itself
                    return;
                }
                for (int i = m_pendingIndex; i < m_pendingCount; i++)
                    m_pending[i]->release(m_pending[i]);
                m_pendingIndex = m_pendingCount = 0;
            }

            void Accept(uint64_t id)
            {
                if (m_messages != nullptr)
                    m_messages->AcceptSessionWithUser(SteamNetworkingIdentity::FromSteamId(id));
                else if (m_p2p != nullptr)
                    m_p2p->AcceptP2PSessionWithUser(id);
            }

            void CloseSession(uint64_t id)
            {
                if (!m_ready || g_steamDown.load())
                    return;
                if (m_messages != nullptr)
                    m_messages->CloseSessionWithUser(SteamNetworkingIdentity::FromSteamId(id));
                else if (m_p2p != nullptr)
                    m_p2p->CloseP2PSessionWithUser(id);
            }

            template <typename Fn>
            static Fn Export(HMODULE module, const char* name)
            {
                return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(module, name)));
            }

            void WaitLog(const char* why)
            {
                if (!m_waitLogged)
                    Log("steam: waiting: %s", why);
                m_waitLogged = true;
            }

            void TryInit()
            {
                // Never LoadLibrary: the game's own steam_api.dll, once the game has initialised it.
                HMODULE api = GetModuleHandleW(L"steam_api.dll");
                if (api == nullptr)
                    return WaitLog("steam_api.dll is not loaded yet");
                auto getUser = Export<GetHSteamUserFn>(api, "SteamAPI_GetHSteamUser");
                auto getPipe = Export<GetHSteamPipeFn>(api, "SteamAPI_GetHSteamPipe");
                auto steamClient = Export<GetInterfaceFn>(api, "SteamClient");
                auto steamUser = Export<GetInterfaceFn>(api, "SteamUser");
                auto steamNetworking = Export<GetInterfaceFn>(api, "SteamNetworking");
                if (getUser == nullptr || getPipe == nullptr || steamClient == nullptr || steamUser == nullptr ||
                    steamNetworking == nullptr)
                {
                    Log("steam: error: steam_api.dll lacks the expected exports; co-op over Steam is off");
                    m_failed = true;
                    return;
                }
                HSteamUser user = getUser();
                HSteamPipe pipe = getPipe();
                auto client = static_cast<ISteamClient014*>(steamClient());
                auto isteamUser = static_cast<ISteamUser017*>(steamUser());
                if (user == 0 || pipe == 0 || client == nullptr || isteamUser == nullptr)
                    return WaitLog("the game has not initialised Steam yet");
                isteamUser->GetSteamID(&m_self);

                if (m_config.steamApi != SteamApi::P2P)
                {
                    m_messages = static_cast<ISteamNetworkingMessages002*>(
                        client->GetISteamGenericInterface(user, pipe, "SteamNetworkingMessages002"));
                    if (m_messages != nullptr)
                    {
                        auto utils = static_cast<ISteamNetworkingUtils004*>(
                            client->GetISteamGenericInterface(user, pipe, "SteamNetworkingUtils004"));
                        m_sockets = static_cast<ISteamNetworkingSocketsRunCallbacks*>(
                            client->GetISteamGenericInterface(user, pipe, "SteamNetworkingSockets012"));
                        if (utils != nullptr)
                        {
                            utils->CheckPingDataUpToDate(1e10f); // InitRelayNetworkAccess: start the relay now
                            if (m_config.host && m_config.peerSteamId == 0)
                            {
                                MessagesSessionRequestFn fn = &OnMessagesSessionRequest;
                                utils->SetConfigValue(kConfigCallbackMessagesSessionRequest, kConfigScopeGlobal, 0,
                                                      kConfigTypePtr, &fn);
                            }
                        }
                    }
                    else if (m_config.steamApi == SteamApi::Messages)
                    {
                        Log("steam: error: the Steam client does not serve SteamNetworkingMessages002 "
                            "(steam_api=messages); co-op over Steam is off");
                        m_failed = true;
                        return;
                    }
                }
                if (m_messages == nullptr)
                {
                    m_p2p = static_cast<ISteamNetworking005*>(steamNetworking());
                    if (m_p2p == nullptr)
                    {
                        Log("steam: error: no Steam networking interface; co-op over Steam is off");
                        m_failed = true;
                        return;
                    }
                    m_p2p->AllowP2PPacketRelay(true);
                }
                m_ready = true;
                if (m_config.host && m_config.peerSteamId == 0)
                    g_wantCallbacks.store(true);
                Log("steam: ready (%s, channel %d); our SteamID is %s (the full id: Steam's own profile page)%s",
                    m_messages ? "SteamNetworkingMessages002" : "SteamNetworking005 P2P", m_config.steamChannel, Tag(m_self).text,
                    m_config.host ? "; the guest sets peer_steamid to it" : "");
                if (m_config.peerSteamId == m_self && m_self != 0)
                    Log("steam: warning: peer_steamid is our own SteamID");
                if (!m_config.host)
                    Log("steam: connecting to host %s", Tag(m_config.peerSteamId).text);
                else if (m_config.peerSteamId != 0)
                    Log("steam: only %s may connect (peer_steamid)", Tag(m_config.peerSteamId).text);
            }
        };
    }

    std::unique_ptr<IDatagramLink> CreateSteamLink(const Config& config, Endpoint::LogFn log)
    {
        if (!config.host && config.peerSteamId == 0)
        {
            log("steam: error: transport=steam with role=guest needs peer_steamid=<the host's SteamID64>");
            return nullptr;
        }
        if (config.peerSteamId != 0 && !IsIndividualSteamId(config.peerSteamId))
        {
            char line[160];
            std::snprintf(line, sizeof(line), "steam: error: peer_steamid=%s is not a SteamID64 of a user account",
                          Tag(config.peerSteamId).text);
            log(line);
            return nullptr;
        }
        if (config.host)
            log(config.peerSteamId != 0 ? "steam: hosting; waiting for the game's Steam"
                                        : "steam: hosting for anyone who calls; waiting for the game's Steam");
        return std::make_unique<SteamLink>(config, std::move(log));
    }

    void SteamGameThreadTick()
    {
        if (!g_wantCallbacks.load() || g_p2pRequest != nullptr || g_steamDown.load())
            return;
        HMODULE api = GetModuleHandleW(L"steam_api.dll");
        if (api == nullptr)
            return;
        auto registerCallback =
            reinterpret_cast<RegisterCallbackFn>(reinterpret_cast<void*>(GetProcAddress(api, "SteamAPI_RegisterCallback")));
        if (registerCallback == nullptr)
            return;
        g_p2pRequest = new RequestCallback(8, 0);                          // P2PSessionRequest_t { CSteamID }
        g_messagesRequest = new RequestCallback(sizeof(SteamNetworkingIdentity), 8); // { SteamNetworkingIdentity }
        g_p2pRequest->callbackFlags |= kCallbackFlagsRegistered;
        g_p2pRequest->callbackId = kP2PSessionRequestCallback;
        registerCallback(g_p2pRequest, kP2PSessionRequestCallback);
        g_messagesRequest->callbackFlags |= kCallbackFlagsRegistered;
        g_messagesRequest->callbackId = kMessagesSessionRequestCallback;
        registerCallback(g_messagesRequest, kMessagesSessionRequestCallback);
    }

    void SteamShutdown()
    {
        if (g_steamDown.exchange(true))
            return;
        HMODULE api = GetModuleHandleW(L"steam_api.dll");
        auto unregister = api != nullptr ? reinterpret_cast<UnregisterCallbackFn>(
                                               reinterpret_cast<void*>(GetProcAddress(api, "SteamAPI_UnregisterCallback")))
                                         : nullptr;
        for (RequestCallback* c : {g_p2pRequest, g_messagesRequest})
            if (c != nullptr && unregister != nullptr && (c->callbackFlags & kCallbackFlagsRegistered))
                unregister(c);
    }
}
