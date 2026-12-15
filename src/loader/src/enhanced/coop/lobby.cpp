// Co-op invites (#176): the Steam lobby and the local test lobby (lobby.h).

#include <windows.h>

#include "lobby.h"

#include "steam_abi.h"

#include "../hook.h"
#include "../log.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>

namespace enhanced::coop::lobby
{
    namespace
    {
        using namespace enhanced::coop::steam;

        std::string Redacted(uint64_t id)
        {
            char t[8];
            invite::RedactId(id, t);
            return t;
        }

        // ---- The request queue (callback 333, the game's handler, the bot) ---------------------------

        SRWLOCK g_requestLock = SRWLOCK_INIT;
        std::vector<Request> g_requests;

        class JoinCallback : public CallbackBase
        {
        public:
            void RunCallResult(void* param, bool, uint64_t) override { RunCallback(param); }
            void RunCallback(void* param) override
            {
                if (param == nullptr)
                    return;
                GameLobbyJoinRequested r;
                std::memcpy(&r, param, sizeof(r));
                PushRequest({r.lobby, r.friendId, "Steam (callback 333)"});
            }
            int GetCallbackSizeBytes() override { return static_cast<int>(sizeof(GameLobbyJoinRequested)); }
        };
        JoinCallback* g_joinCallback; // never freed: steam_api.dll keeps it until the process exits

        // GameRichPresenceJoinRequested_t (337): an "Invite to Play" (InviteUserToGame with our
        // connect_private string) accepted while the game runs.
        class PresenceJoinCallback : public CallbackBase
        {
        public:
            void RunCallResult(void* param, bool, uint64_t) override { RunCallback(param); }
            void RunCallback(void* param) override
            {
                if (param == nullptr)
                    return;
                GameRichPresenceJoinRequested r;
                std::memcpy(&r, param, sizeof(r));
                r.connect[sizeof(r.connect) - 1] = '\0';
                uint64_t lobby = invite::ParseConnectString(r.connect);
                if (lobby == 0)
                {
                    enhanced::Log("coop: invite: a game invite (callback 337) without +connect_lobby (%u characters): ignored",
                                 static_cast<unsigned>(std::strlen(r.connect)));
                    return;
                }
                PushRequest({lobby, r.friendId, "Steam (callback 337, Invite to Play)"});
            }
            int GetCallbackSizeBytes() override { return static_cast<int>(sizeof(GameRichPresenceJoinRequested)); }
        };
        PresenceJoinCallback* g_presenceJoinCallback; // never freed, as g_joinCallback

        // GameOverlayActivated_t (331): { u8 active } in SDK 1.29. Runs in the game's SteamAPI_RunCallbacks.
        volatile LONG g_overlayChanges; // bit 0: a change is waiting, bit 1: active
        class OverlayCallback : public CallbackBase
        {
        public:
            void RunCallResult(void* param, bool, uint64_t) override { RunCallback(param); }
            void RunCallback(void* param) override
            {
                if (param == nullptr)
                    return;
                uint8_t active = *static_cast<const uint8_t*>(param);
                InterlockedExchange(&g_overlayChanges, active != 0 ? 3 : 1);
            }
            int GetCallbackSizeBytes() override { return static_cast<int>(sizeof(GameOverlayActivated)); }
        };
        OverlayCallback* g_overlayCallback; // never freed, as g_joinCallback

        // The game's GameLobbyJoinRequested_t handler (__thiscall(helper*, param), ret 4): replaced.
        constexpr uintptr_t kGameJoinHandler = 0x682680;
        void __fastcall Hook_GameJoinHandler(void* /*self*/, void* /*edx*/, const GameLobbyJoinRequested* p)
        {
            if (p != nullptr)
                PushRequest({p->lobby, p->friendId, "the game's 333 handler"});
        }

        template <typename Fn>
        Fn Export(HMODULE module, const char* name)
        {
            return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(module, name)));
        }

        // ---- Steam ---------------------------------------------------------------------------------

        class SteamLobby : public ILobby
        {
        public:
            SteamLobby(std::string loader, uint32_t protocol) : m_loader(std::move(loader)), m_protocol(protocol) {}

            const char* Kind() const override { return "steam"; }

            bool Ready() override
            {
                if (m_dead)
                    return false;
                if (m_mm != nullptr)
                    return true;
                HMODULE api = GetModuleHandleW(L"steam_api.dll");
                if (api == nullptr)
                    return false;
                auto getUser = Export<GetHSteamUserFn>(api, "SteamAPI_GetHSteamUser");
                auto mm = Export<GetInterfaceFn>(api, "SteamMatchmaking");
                auto friends = Export<GetInterfaceFn>(api, "SteamFriends");
                auto utils = Export<GetInterfaceFn>(api, "SteamUtils");
                auto user = Export<GetInterfaceFn>(api, "SteamUser");
                if (getUser == nullptr || mm == nullptr || friends == nullptr || utils == nullptr || user == nullptr)
                {
                    if (!m_exportsLogged)
                        Log("coop: invite: steam_api.dll lacks the matchmaking exports; invites are off");
                    m_exportsLogged = true;
                    return false;
                }
                if (getUser() == 0)
                    return false;
                auto m = static_cast<ISteamMatchmaking009*>(mm());
                auto f = static_cast<ISteamFriends014*>(friends());
                auto u = static_cast<ISteamUtils007*>(utils());
                auto su = static_cast<ISteamUser017*>(user());
                if (m == nullptr || f == nullptr || u == nullptr || su == nullptr)
                    return false;
                su->GetSteamID(&m_self);
                m_user = su;
                m_mm = m;
                m_friends = f;
                m_utils = u;
                Log("coop: invite: Steam is up (app %u, overlay %s, %s); we are %s", m_utils->GetAppID(),
                    m_utils->IsOverlayEnabled() ? "enabled" : "not enabled (yet)", su->BLoggedOn() ? "logged on" : "NOT logged on (offline?)",
                    Redacted(m_self).c_str());
                return true;
            }

            uint64_t Self() override { return m_self; }

            std::string NameOf(uint64_t id) override
            {
                if (!Ready() || id == 0)
                    return {};
                const char* n = id == m_self ? m_friends->GetPersonaName() : m_friends->GetFriendPersonaName(id);
                return n != nullptr && std::strcmp(n, "[unknown]") != 0 ? n : "";
            }

            std::string SelfName() override { return NameOf(m_self); }

            void Update(uint64_t now) override
            {
                if (!Ready())
                    return;
                if (!m_wanted && m_own != 0)
                {
                    m_mm->LeaveLobby(m_own);
                    Log("coop: invite: left our own lobby %s", Redacted(m_own).c_str());
                    m_own = 0;
                }
                // Once a second (an IPC call into the Steam client).
                if (now >= m_logonCheckMs)
                {
                    m_logonCheckMs = now + 1000;
                    bool loggedOn = m_user->BLoggedOn();
                    if (loggedOn != m_loggedOn)
                        Log("coop: invite: Steam %s", loggedOn ? "is logged on: our lobby can open" : "isn't logged on (offline): our lobby waits for it");
                    m_loggedOn = loggedOn;
                }
                bool loggedOn = m_loggedOn;
                if (m_wanted && m_own == 0 && m_createCall == 0 && loggedOn && now >= m_nextCreateMs && m_createFailures < 5)
                {
                    // PRIVATE only: nobody can join it but the friends this player invites.
                    m_createCall = m_mm->CreateLobby(kLobbyTypePrivate, 2);
                    Log("coop: invite: creating our private lobby (2 players)%s", m_createCall == 0 ? ": refused" : "");
                    if (m_createCall == 0)
                        Retry(now);
                }
                if (m_createCall != 0)
                {
                    bool failed = false;
                    if (m_utils->IsAPICallCompleted(m_createCall, &failed))
                    {
                        LobbyCreated r{};
                        bool failed2 = false;
                        bool got = m_utils->GetAPICallResult(m_createCall, &r, sizeof(r), kLobbyCreatedCallback, &failed2);
                        m_createCall = 0;
                        if (got && !failed && !failed2 && r.result == kResultOK && r.lobby != 0)
                        {
                            if (!m_wanted)
                                m_mm->LeaveLobby(r.lobby);
                            else
                                Opened(r.lobby);
                        }
                        else
                        {
                            // EResult 3 = no connection: Steam offline, or not logged on to its servers.
                            Log("coop: invite: creating the lobby failed (EResult %d%s; %s); retrying in 30 s", r.result,
                                failed || failed2 ? ", I/O failure" : "", m_user->BLoggedOn() ? "logged on" : "not logged on");
                            Retry(now);
                        }
                    }
                }
                if (m_enterCall != 0)
                {
                    bool failed = false;
                    if (m_utils->IsAPICallCompleted(m_enterCall, &failed))
                    {
                        LobbyEnter r{};
                        bool failed2 = false;
                        bool got = m_utils->GetAPICallResult(m_enterCall, &r, sizeof(r), kLobbyEnterCallback, &failed2);
                        m_enterCall = 0;
                        m_enter.lobby = m_entering;
                        m_enter.ok = got && !failed && !failed2 && r.response == kChatRoomEnterSuccess;
                        m_enter.full = got && r.response == kChatRoomEnterFull;
                        m_enter.response = got ? r.response : 0;
                        m_enterDone = true;
                        if (m_enter.ok)
                            m_entered = m_entering;
                        Log("coop: invite: entered lobby %s: %s (response %u)", Redacted(m_entering).c_str(), m_enter.ok ? "ok" : "failed",
                            got ? r.response : 0);
                    }
                }
            }

            uint64_t Own() const override { return m_own; }
            void SetOwnWanted(bool wanted) override { m_wanted = wanted; }

            std::vector<invite::Member> Members() override
            {
                std::vector<invite::Member> out;
                if (!Ready() || m_own == 0)
                    return out;
                int n = m_mm->GetNumLobbyMembers(m_own);
                for (int i = 0; i < n && i < 8; i++)
                {
                    uint64_t id = 0;
                    m_mm->GetLobbyMemberByIndex(&id, m_own, i);
                    if (id == 0 || id == m_self)
                        continue;
                    const char* s = m_mm->GetLobbyMemberData(m_own, id, invite::kKeyMemberState);
                    out.push_back({id, invite::ParseMemberState(s != nullptr ? s : "")});
                }
                return out;
            }

            bool OpenInviteDialog() override
            {
                if (!Ready() || m_own == 0)
                    return false;
                m_friends->ActivateGameOverlayInviteDialog(m_own);
                return true;
            }

            void SetPrivateConnect(bool on) override
            {
                if (!Ready())
                    return;
                std::string want = on && m_loggedOn ? invite::BuildPrivateConnect(m_own) : std::string();
                if (want == m_privateConnect)
                    return;
                uint64_t now = GetTickCount64();
                if (now < m_privateConnectRetryMs)
                    return;
                bool ok = m_friends->SetRichPresence(invite::kPresenceConnectPrivate, want.c_str());
                const char* back = m_friends->GetFriendRichPresence(m_self, invite::kPresenceConnectPrivate);
                std::string backText = back != nullptr ? back : "";
                Log("coop: invite: rich presence connect_private %s for the friends list's Invite to Play: SetRichPresence %s; "
                    "read back: %s",
                    want.empty() ? "deleted" : ("= +connect_lobby " + Redacted(m_own)).c_str(), ok ? "true" : "FALSE",
                    backText == want ? (want.empty() ? "empty, as set" : "the same") : backText.empty() ? "empty" : "different");
                if (ok)
                {
                    m_privateConnect = want;
                    m_privateConnectRetryMs = 0;
                }
                else
                    m_privateConnectRetryMs = now + 10000;
            }

            bool CanKnock() const override { return true; }

            void SetKnock(uint64_t lobby) override
            {
                if (!Ready() || lobby == m_knock)
                    return;
                std::string v = invite::BuildKnock(lobby);
                bool ok = m_friends->SetRichPresence(invite::kPresenceKnock, v.c_str());
                Log("coop: invite: rich presence enhanced_knock %s: SetRichPresence %s", lobby != 0 ? ("= lobby " + Redacted(lobby)).c_str() : "deleted",
                    ok ? "true" : "FALSE");
                m_knock = lobby; // not retried: the guest tries again every 2 s and the knock is set again on the next one
            }

            std::vector<uint64_t> Knocks(uint64_t now) override
            {
                std::vector<uint64_t> out;
                // Only while our connect_private is set: without it nobody has our lobby id to knock with.
                if (!Ready() || m_own == 0 || m_privateConnect.empty() || now < m_nextKnockCheckMs)
                    return out;
                m_nextKnockCheckMs = now + 1000;
                LARGE_INTEGER t0, t1, freq;
                QueryPerformanceCounter(&t0);
                int n = m_friends->GetFriendCount(kFriendFlagImmediate);
                int inGame = 0;
                for (int i = 0; i < n && i < 4000; i++)
                {
                    uint64_t id = 0;
                    m_friends->GetFriendByIndex(&id, i, kFriendFlagImmediate);
                    if (id == 0)
                        continue;
                    // The cheap check first: rich presence only reaches friends in this game anyway.
                    steam::FriendGameInfo game{};
                    if (!m_friends->GetFriendGamePlayed(id, &game) || !invite::PlaysApp(game.gameId, steam::kAppId))
                        continue;
                    inGame++;
                    if (invite::KnockMatches(m_friends->GetFriendRichPresence(id, invite::kPresenceKnock), m_own))
                        out.push_back(id);
                }
                QueryPerformanceCounter(&t1);
                QueryPerformanceFrequency(&freq);
                double ms = 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(freq.QuadPart);
                // The scan's cost, the first time and whenever it is slow (finding 6: it runs on the game thread).
                if (!m_knockScanLogged || ms > 2.0)
                {
                    m_knockScanLogged = true;
                    Log("coop: invite: host: knock scan: %d friend(s), %d in this game, %zu knock(s): %.3f ms", n, inGame, out.size(), ms);
                }
                return out;
            }

            bool Admit(uint64_t id) override
            {
                if (!Ready() || m_own == 0)
                    return false;
                bool ok = m_mm->InviteUserToLobby(m_own, id);
                Log("coop: invite: host: lobby invite for friend %s who knocked on our lobby %s: InviteUserToLobby %s", Redacted(id).c_str(),
                    Redacted(m_own).c_str(), ok ? "true" : "FALSE");
                return ok;
            }

            bool LoggedOn() override { return Ready() && m_loggedOn; }
            bool OverlayEnabled() override { return Ready() && m_utils->IsOverlayEnabled(); }

            void Enter(uint64_t lobby) override
            {
                if (!Ready())
                    return;
                m_entering = lobby;
                m_enterDone = false;
                m_enterCall = m_mm->JoinLobby(lobby);
                if (m_enterCall == 0)
                {
                    m_enter = {lobby, false, false};
                    m_enterDone = true;
                }
            }

            bool PollEnter(EnterResult& out) override
            {
                if (!m_enterDone)
                    return false;
                m_enterDone = false;
                out = m_enter;
                return true;
            }

            invite::LobbyInfo Info(uint64_t lobby) override
            {
                if (!Ready())
                    return {};
                return invite::ReadLobby([&](const char* key) { return m_mm->GetLobbyData(lobby, key); });
            }

            void SetMemberState(uint64_t lobby, invite::MemberState state) override
            {
                if (Ready() && lobby != 0)
                    m_mm->SetLobbyMemberData(lobby, invite::kKeyMemberState, invite::MemberStateText(state));
            }

            void Leave(uint64_t lobby) override
            {
                if (Ready() && lobby != 0 && lobby != m_own)
                {
                    m_mm->LeaveLobby(lobby);
                    Log("coop: invite: left lobby %s", Redacted(lobby).c_str());
                    if (lobby == m_entered)
                        m_entered = 0;
                }
            }

            void Shutdown() override
            {
                if (m_dead || m_mm == nullptr)
                {
                    m_dead = true;
                    return;
                }
                int presence = 0;
                if (!m_privateConnect.empty())
                    presence += m_friends->SetRichPresence(invite::kPresenceConnectPrivate, "") ? 1 : 0;
                if (m_knock != 0)
                    presence += m_friends->SetRichPresence(invite::kPresenceKnock, "") ? 1 : 0;
                if (m_entered != 0 && m_entered != m_own)
                    m_mm->LeaveLobby(m_entered);
                if (m_own != 0)
                    m_mm->LeaveLobby(m_own);
                Log("shutdown: Steam lobby: left%s%s%s; rich presence deleted: %d", m_own != 0 ? " our own lobby" : "",
                    m_entered != 0 ? " the host's lobby" : "", m_own == 0 && m_entered == 0 ? " nothing (no lobby)" : "", presence);
                m_own = m_entered = 0;
                m_privateConnect.clear();
                m_knock = 0;
                m_dead = true;
            }

        private:
            std::string m_loader;
            uint32_t m_protocol;
            std::string m_privateConnect; // what connect_private holds ("" = deleted)
            uint64_t m_privateConnectRetryMs = 0;
            uint64_t m_knock = 0;          // what enhanced_knock names
            uint64_t m_nextKnockCheckMs = 0;
            bool m_knockScanLogged = false;
            static constexpr int kFriendFlagImmediate = 4;
            ISteamMatchmaking009* m_mm = nullptr;
            ISteamFriends014* m_friends = nullptr;
            ISteamUtils007* m_utils = nullptr;
            ISteamUser017* m_user = nullptr;
            bool m_loggedOn = true; // as of the last check (a change is logged)
            uint64_t m_logonCheckMs = 0;
            uint64_t m_self = 0;
            bool m_exportsLogged = false;
            bool m_dead = false;      // Shutdown ran: Steam is going away
            uint64_t m_entered = 0;   // the lobby we entered as a guest (until left)
            bool m_wanted = true;
            uint64_t m_own = 0;
            SteamApiCall m_createCall = 0;
            uint64_t m_nextCreateMs = 0;
            int m_createFailures = 0;
            SteamApiCall m_enterCall = 0;
            uint64_t m_entering = 0;
            bool m_enterDone = false;
            EnterResult m_enter;

            void Retry(uint64_t now)
            {
                m_createFailures++;
                m_nextCreateMs = now + 30000;
            }

            void Opened(uint64_t lobby)
            {
                m_own = lobby;
                int set = 0, total = 0;
                for (const auto& [k, v] : invite::LobbyData(m_self, m_loader, m_protocol))
                {
                    total++;
                    set += m_mm->SetLobbyData(lobby, k.c_str(), v.c_str()) ? 1 : 0;
                }
                m_mm->SetLobbyJoinable(lobby, true);
                // Read back what Steam holds (the one-account check of #176).
                invite::LobbyInfo back = Info(lobby);
                uint64_t owner = 0;
                m_mm->GetLobbyOwner(&owner, lobby);
                Log("coop: invite: our private lobby %s is open: data %d/%d set; read back: marker %d, host %s, loader %s, "
                    "protocol %u; owner %s, members %d of %d",
                    Redacted(lobby).c_str(), set, total, back.marker ? 1 : 0, back.host == m_self ? "us" : "NOT us",
                    back.loader == m_loader ? "ours" : back.loader.c_str(), back.protocol, owner == m_self ? "us" : "NOT us",
                    m_mm->GetNumLobbyMembers(lobby), m_mm->GetLobbyMemberLimit(lobby));
            }
        };

        // ---- Local (tests) -------------------------------------------------------------------------

        using Kv = std::map<std::string, std::string>;

        Kv ReadKv(const std::wstring& path)
        {
            Kv kv;
            HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, 0, nullptr);
            if (f == INVALID_HANDLE_VALUE)
                return kv;
            char buf[4096];
            DWORD n = 0;
            if (!ReadFile(f, buf, sizeof(buf), &n, nullptr))
                n = 0;
            CloseHandle(f);
            std::string text(buf, n);
            size_t at = 0;
            while (at < text.size())
            {
                size_t end = text.find_first_of("\r\n", at);
                std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
                at = end == std::string::npos ? text.size() : end + 1;
                size_t eq = line.find('=');
                if (eq != std::string::npos)
                    kv[line.substr(0, eq)] = line.substr(eq + 1);
            }
            return kv;
        }

        bool WriteKv(const std::wstring& path, const Kv& kv)
        {
            std::string text;
            for (const auto& [k, v] : kv)
                text += k + "=" + v + "\r\n";
            std::wstring tmp = path + L".tmp";
            HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            if (f == INVALID_HANDLE_VALUE)
                return false;
            DWORD n = 0;
            bool ok = WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &n, nullptr) && n == text.size();
            CloseHandle(f);
            return ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
        }

        bool ProcessAlive(uint32_t pid)
        {
            HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (p == nullptr)
                return false;
            DWORD code = 0;
            bool alive = GetExitCodeProcess(p, &code) && code == STILL_ACTIVE;
            CloseHandle(p);
            return alive;
        }

        class LocalLobby : public ILobby
        {
        public:
            LocalLobby(std::wstring dir, std::string name, uint16_t port, std::string loader, uint32_t protocol, bool inviteOnly)
                : m_dir(std::move(dir)), m_name(std::move(name)), m_port(port), m_loader(std::move(loader)), m_protocol(protocol),
                  m_inviteOnly(inviteOnly)
            {
                m_pid = GetCurrentProcessId();
                m_self = 0x0110000100000000ull | m_pid;
                CreateDirectoryW(m_dir.c_str(), nullptr);
            }

            ~LocalLobby() override
            {
                if (m_own != 0)
                    DeleteFileW(LobbyPath(m_own).c_str());
            }

            const char* Kind() const override { return "local"; }
            bool Ready() override { return true; }
            uint64_t Self() override { return m_self; }
            std::string NameOf(uint64_t id) override
            {
                auto it = m_names.find(id);
                return it != m_names.end() ? it->second : std::string();
            }
            std::string SelfName() override { return m_name; }

            void Update(uint64_t) override
            {
                if (!m_wanted && m_own != 0)
                {
                    DeleteFileW(LobbyPath(m_own).c_str());
                    enhanced::Log("coop: invite: left our own (local) lobby 0x%016llX", static_cast<unsigned long long>(m_own));
                    m_own = 0;
                }
                if (m_wanted && m_own == 0)
                {
                    uint64_t lobby = 0x0186000000000000ull | m_pid;
                    char udp[32];
                    std::snprintf(udp, sizeof(udp), "127.0.0.1:%u", static_cast<unsigned>(m_port));
                    Kv kv;
                    for (const auto& [k, v] : invite::LobbyData(0, m_loader, m_protocol, udp, m_name))
                        kv[k] = v;
                    kv["pid"] = std::to_string(m_pid);
                    if (m_inviteOnly)
                        kv["invite_only"] = "1";
                    if (WriteKv(LobbyPath(lobby), kv))
                    {
                        m_own = lobby;
                        enhanced::Log("coop: invite: our local lobby 0x%016llX is open (%ls, UDP port %u%s)", static_cast<unsigned long long>(lobby),
                                     m_dir.c_str(), static_cast<unsigned>(m_port), m_inviteOnly ? ", invite only" : "");
                    }
                }
            }

            uint64_t Own() const override { return m_own; }
            void SetOwnWanted(bool wanted) override { m_wanted = wanted; }

            std::vector<invite::Member> Members() override
            {
                std::vector<invite::Member> out;
                if (m_own == 0)
                    return out;
                for (const auto& [id, kv] : MemberFiles(m_own))
                {
                    if (id == m_self)
                        continue;
                    auto name = kv.find("name");
                    if (name != kv.end())
                        m_names[id] = name->second;
                    auto st = kv.find(invite::kKeyMemberState);
                    out.push_back({id, invite::ParseMemberState(st != kv.end() ? st->second : "")});
                }
                return out;
            }

            bool OpenInviteDialog() override { return false; }
            void SetPrivateConnect(bool) override {}
            bool CanKnock() const override { return m_inviteOnly; }

            void SetKnock(uint64_t lobby) override
            {
                if (lobby == m_knock)
                    return;
                if (m_knock != 0)
                    DeleteFileW(ExtraPath(m_knock, L"knock", m_self).c_str());
                if (lobby != 0)
                    WriteKv(ExtraPath(lobby, L"knock", m_self), {{"pid", std::to_string(m_pid)}});
                enhanced::Log("coop: invite: knock on local lobby 0x%016llX: %s", static_cast<unsigned long long>(lobby != 0 ? lobby : m_knock),
                             lobby != 0 ? "written" : "deleted");
                m_knock = lobby;
            }

            std::vector<uint64_t> Knocks(uint64_t now) override
            {
                std::vector<uint64_t> out;
                if (m_own == 0 || now < m_nextKnockCheckMs)
                    return out;
                m_nextKnockCheckMs = now + 1000;
                for (const auto& [id, kv] : Files(m_own, L"knock"))
                    if (GetFileAttributesW(ExtraPath(m_own, L"invited", id).c_str()) == INVALID_FILE_ATTRIBUTES)
                        out.push_back(id);
                return out;
            }

            bool Admit(uint64_t id) override
            {
                if (m_own == 0)
                    return false;
                bool ok = WriteKv(ExtraPath(m_own, L"invited", id), {{"pid", std::to_string(m_pid)}});
                enhanced::Log("coop: invite: host: player 0x%016llX knocked on our local lobby: lobby invite %s", static_cast<unsigned long long>(id),
                             ok ? "written" : "NOT written");
                return ok;
            }

            bool LoggedOn() override { return true; }
            bool OverlayEnabled() override { return false; }

            void Enter(uint64_t lobby) override
            {
                m_enter = {lobby, false, false, 2};
                m_enterDone = true;
                Kv kv = ReadKv(LobbyPath(lobby));
                auto pid = kv.find("pid");
                if (kv.empty() || pid == kv.end() || !ProcessAlive(static_cast<uint32_t>(std::strtoul(pid->second.c_str(), nullptr, 10))))
                {
                    enhanced::Log("coop: invite: local lobby 0x%016llX: not open", static_cast<unsigned long long>(lobby));
                    return;
                }
                auto only = kv.find("invite_only");
                if (only != kv.end() && only->second == "1" &&
                    GetFileAttributesW(ExtraPath(lobby, L"invited", m_self).c_str()) == INVALID_FILE_ATTRIBUTES)
                {
                    m_enter.response = 3;
                    enhanced::Log("coop: invite: local lobby 0x%016llX is invite only and has no lobby invite for us (response 3)",
                                 static_cast<unsigned long long>(lobby));
                    return;
                }
                for (const auto& [id, m] : MemberFiles(lobby))
                    if (id != m_self)
                    {
                        m_enter.full = true;
                        m_enter.response = 4;
                        enhanced::Log("coop: invite: local lobby 0x%016llX is full", static_cast<unsigned long long>(lobby));
                        return;
                    }
                m_member = {{"pid", std::to_string(m_pid)}, {"name", m_name}};
                m_enter.ok = WriteKv(MemberPath(lobby, m_self), m_member);
                m_enter.response = m_enter.ok ? 1 : 5;
                enhanced::Log("coop: invite: entered local lobby 0x%016llX: %s", static_cast<unsigned long long>(lobby), m_enter.ok ? "ok" : "write failed");
            }

            bool PollEnter(EnterResult& out) override
            {
                if (!m_enterDone)
                    return false;
                m_enterDone = false;
                out = m_enter;
                return true;
            }

            invite::LobbyInfo Info(uint64_t lobby) override
            {
                Kv kv = ReadKv(LobbyPath(lobby));
                auto info = invite::ReadLobby([&](const char* key) -> const char* {
                    auto it = kv.find(key);
                    return it != kv.end() ? it->second.c_str() : nullptr;
                });
                m_names[lobby] = info.name; // the guest names the host by its lobby
                return info;
            }

            void SetMemberState(uint64_t lobby, invite::MemberState state) override
            {
                m_member[invite::kKeyMemberState] = invite::MemberStateText(state);
                WriteKv(MemberPath(lobby, m_self), m_member);
            }

            void Leave(uint64_t lobby) override
            {
                if (lobby == 0 || lobby == m_own)
                    return;
                DeleteFileW(MemberPath(lobby, m_self).c_str());
                enhanced::Log("coop: invite: left local lobby 0x%016llX", static_cast<unsigned long long>(lobby));
                if (lobby == m_enter.lobby)
                    m_enter.lobby = 0;
            }

            void Shutdown() override
            {
                if (m_enter.lobby != 0 && m_enter.ok)
                    DeleteFileW(MemberPath(m_enter.lobby, m_self).c_str());
                if (m_knock != 0)
                    DeleteFileW(ExtraPath(m_knock, L"knock", m_self).c_str());
                if (m_own != 0)
                    DeleteFileW(LobbyPath(m_own).c_str());
                enhanced::Log("shutdown: local lobby: files deleted (own lobby %s)", m_own != 0 ? "yes" : "none");
                m_own = 0;
                m_knock = 0;
                m_wanted = false;
            }

        private:
            std::wstring m_dir;
            std::string m_name;
            uint16_t m_port;
            std::string m_loader;
            uint32_t m_protocol;
            uint32_t m_pid = 0;
            uint64_t m_self = 0;
            bool m_wanted = true;
            uint64_t m_own = 0;
            bool m_enterDone = false;
            EnterResult m_enter;
            Kv m_member;
            std::map<uint64_t, std::string> m_names;
            bool m_inviteOnly = false;
            uint64_t m_knock = 0;
            uint64_t m_nextKnockCheckMs = 0;

            // lobby-<lobby>-<kind>-<player>.ini: the knock (the guest's) and the lobby invite (the host's).
            std::wstring ExtraPath(uint64_t lobby, const wchar_t* kind, uint64_t player) const
            {
                wchar_t name[96];
                swprintf_s(name, L"\\lobby-%016llX-%ls-%016llX.ini", static_cast<unsigned long long>(lobby), kind,
                           static_cast<unsigned long long>(player));
                return m_dir + name;
            }

            // The <kind> files of a lobby whose writer still runs.
            std::vector<std::pair<uint64_t, Kv>> Files(uint64_t lobby, const wchar_t* kind)
            {
                std::vector<std::pair<uint64_t, Kv>> out;
                wchar_t pattern[96];
                swprintf_s(pattern, L"\\lobby-%016llX-%ls-*.ini", static_cast<unsigned long long>(lobby), kind);
                WIN32_FIND_DATAW fd;
                HANDLE h = FindFirstFileW((m_dir + pattern).c_str(), &fd);
                if (h == INVALID_HANDLE_VALUE)
                    return out;
                do
                {
                    const wchar_t* dash = wcsrchr(fd.cFileName, L'-');
                    if (dash == nullptr)
                        continue;
                    Kv kv = ReadKv(m_dir + L"\\" + fd.cFileName);
                    auto pid = kv.find("pid");
                    if (pid == kv.end() || !ProcessAlive(static_cast<uint32_t>(std::strtoul(pid->second.c_str(), nullptr, 10))))
                        continue;
                    out.emplace_back(wcstoull(dash + 1, nullptr, 16), std::move(kv));
                } while (FindNextFileW(h, &fd));
                FindClose(h);
                return out;
            }

            std::wstring LobbyPath(uint64_t lobby) const
            {
                wchar_t name[64];
                swprintf_s(name, L"\\lobby-%016llX.ini", static_cast<unsigned long long>(lobby));
                return m_dir + name;
            }

            std::wstring MemberPath(uint64_t lobby, uint64_t member) const
            {
                wchar_t name[80];
                swprintf_s(name, L"\\lobby-%016llX-member-%016llX.ini", static_cast<unsigned long long>(lobby),
                           static_cast<unsigned long long>(member));
                return m_dir + name;
            }

            // The member files of a lobby whose process still runs.
            std::vector<std::pair<uint64_t, Kv>> MemberFiles(uint64_t lobby)
            {
                std::vector<std::pair<uint64_t, Kv>> out;
                wchar_t pattern[80];
                swprintf_s(pattern, L"\\lobby-%016llX-member-*.ini", static_cast<unsigned long long>(lobby));
                WIN32_FIND_DATAW fd;
                HANDLE h = FindFirstFileW((m_dir + pattern).c_str(), &fd);
                if (h == INVALID_HANDLE_VALUE)
                    return out;
                do
                {
                    const wchar_t* dash = wcsrchr(fd.cFileName, L'-');
                    if (dash == nullptr)
                        continue;
                    uint64_t id = wcstoull(dash + 1, nullptr, 16);
                    Kv kv = ReadKv(m_dir + L"\\" + fd.cFileName);
                    auto pid = kv.find("pid");
                    if (pid == kv.end() || !ProcessAlive(static_cast<uint32_t>(std::strtoul(pid->second.c_str(), nullptr, 10))))
                        continue;
                    out.emplace_back(id, std::move(kv));
                } while (FindNextFileW(h, &fd));
                FindClose(h);
                return out;
            }
        };
    }

    std::unique_ptr<ILobby> CreateSteamLobby(const std::string& ourLoader, uint32_t protocol)
    {
        return std::make_unique<SteamLobby>(ourLoader, protocol);
    }

    std::unique_ptr<ILobby> CreateLocalLobby(const std::wstring& dir, const std::string& name, uint16_t port,
                                             const std::string& ourLoader, uint32_t protocol, bool inviteOnly)
    {
        return std::make_unique<LocalLobby>(dir, name, port, ourLoader, protocol, inviteOnly);
    }

    void PushRequest(const Request& r)
    {
        AcquireSRWLockExclusive(&g_requestLock);
        if (g_requests.size() < 16)
            g_requests.push_back(r);
        ReleaseSRWLockExclusive(&g_requestLock);
    }

    bool PopRequest(Request& out)
    {
        AcquireSRWLockExclusive(&g_requestLock);
        bool any = !g_requests.empty();
        if (any)
        {
            out = g_requests.front();
            g_requests.erase(g_requests.begin());
        }
        ReleaseSRWLockExclusive(&g_requestLock);
        return any;
    }

    bool RegisterJoinCallback()
    {
        if (g_joinCallback != nullptr)
            return true;
        HMODULE api = GetModuleHandleW(L"steam_api.dll");
        if (api == nullptr)
            return false;
        auto registerCallback = Export<RegisterCallbackFn>(api, "SteamAPI_RegisterCallback");
        auto getUser = Export<GetHSteamUserFn>(api, "SteamAPI_GetHSteamUser");
        if (registerCallback == nullptr || getUser == nullptr || getUser() == 0)
            return false;
        g_joinCallback = new JoinCallback();
        g_joinCallback->callbackFlags |= kCallbackFlagsRegistered;
        g_joinCallback->callbackId = kGameLobbyJoinRequestedCallback;
        registerCallback(g_joinCallback, kGameLobbyJoinRequestedCallback);
        g_presenceJoinCallback = new PresenceJoinCallback();
        g_presenceJoinCallback->callbackFlags |= kCallbackFlagsRegistered;
        g_presenceJoinCallback->callbackId = kGameRichPresenceJoinRequestedCallback;
        registerCallback(g_presenceJoinCallback, kGameRichPresenceJoinRequestedCallback);
        enhanced::Log("coop: invite: our GameLobbyJoinRequested_t (333) and GameRichPresenceJoinRequested_t (337) callbacks are registered");
        return true;
    }

    bool RegisterOverlayCallback()
    {
        if (g_overlayCallback != nullptr)
            return true;
        HMODULE api = GetModuleHandleW(L"steam_api.dll");
        if (api == nullptr)
            return false;
        auto registerCallback = Export<RegisterCallbackFn>(api, "SteamAPI_RegisterCallback");
        auto getUser = Export<GetHSteamUserFn>(api, "SteamAPI_GetHSteamUser");
        if (registerCallback == nullptr || getUser == nullptr || getUser() == 0)
            return false;
        g_overlayCallback = new OverlayCallback();
        g_overlayCallback->callbackFlags |= kCallbackFlagsRegistered;
        g_overlayCallback->callbackId = kGameOverlayActivatedCallback;
        registerCallback(g_overlayCallback, kGameOverlayActivatedCallback);
        enhanced::Log("coop: invite: our GameOverlayActivated_t (331) callback is registered");
        return true;
    }

    void UnregisterCallbacks()
    {
        HMODULE api = GetModuleHandleW(L"steam_api.dll");
        auto unregister = api != nullptr ? Export<UnregisterCallbackFn>(api, "SteamAPI_UnregisterCallback") : nullptr;
        int n = 0;
        for (CallbackBase* c : std::initializer_list<CallbackBase*>{g_joinCallback, g_presenceJoinCallback, g_overlayCallback})
            if (c != nullptr && unregister != nullptr && (c->callbackFlags & kCallbackFlagsRegistered))
            {
                unregister(c);
                n++;
            }
        if (n != 0)
            enhanced::Log("shutdown: %d Steam callback(s) unregistered (333, 337, 331)", n);
    }

    bool PopOverlayChange(bool& active)
    {
        LONG v = InterlockedExchange(&g_overlayChanges, 0);
        active = (v & 2) != 0;
        return (v & 1) != 0;
    }

    bool HookGameJoinHandler()
    {
        const uint8_t expected[] = {0x56, 0x8B, 0x74, 0x24, 0x08}; // push esi; mov esi, [esp+8]
        if (std::memcmp(reinterpret_cast<const void*>(kGameJoinHandler), expected, sizeof(expected)) != 0)
            return false;
        uint8_t jump[5] = {0xE9};
        int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_GameJoinHandler) - (kGameJoinHandler + 5));
        std::memcpy(jump + 1, &rel, 4);
        return WriteMemory(reinterpret_cast<void*>(kGameJoinHandler), jump, sizeof(jump));
    }
}
