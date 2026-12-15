#pragma once

// The few Steam interfaces co-op calls, as raw vtables (32-bit Windows only).
//
// The game ships an old steam_api.dll (FileVersion 02.19.34.93: SteamClient014, SteamNetworking005)
// that has no flat API and no SteamNetworkingSockets/Messages. The Steam client itself serves every
// interface version it knows through ISteamClient::GetISteamGenericInterface, so the newer
// interfaces are reachable by name; we only need their vtable layouts. Each class below declares
// the virtual methods of one interface version in the order of the public Steamworks SDK headers,
// up to the last one we call (later methods are never called, so they are left out). Method names
// are kept distinct (no overloads) so MSVC and GCC lay the vtables out the same way, and both use
// __thiscall for member functions on i686.
//
// A method returning a class (ISteamUser::GetSteamID returns CSteamID) is called by MSVC with a
// hidden return pointer, so it is declared returning through an explicit pointer.
//
// Sources: Steamworks SDK 1.30 isteamclient.h / isteamnetworking.h / isteamuser.h, and
// GameNetworkingSockets include/steam/ (isteamnetworkingmessages.h, isteamnetworkingutils.h,
// isteamnetworkingsockets.h, steamnetworkingtypes.h), https://github.com/ValveSoftware/GameNetworkingSockets

#include <cstddef>
#include <cstdint>

namespace enhanced::coop::steam
{
    using HSteamUser = int32_t;
    using HSteamPipe = int32_t;

    inline constexpr uint32_t kAppId = 339340; // Resident Evil 0 HD

    // A SteamID64 of an individual account (universe Public, type Individual, instance Desktop).
    inline bool IsIndividualSteamId(uint64_t id)
    {
        return (id >> 56) == 1 && ((id >> 52) & 0xF) == 1 && ((id >> 32) & 0xFFFFF) == 1 && (id & 0xFFFFFFFFu) != 0;
    }

    // steam_api.dll exports (cdecl).
    using SteamApiInitFn = bool (*)();
    using SteamApiShutdownFn = void (*)();
    using SteamApiRunCallbacksFn = void (*)();
    using GetHSteamUserFn = HSteamUser (*)();
    using GetHSteamPipeFn = HSteamPipe (*)();
    using GetInterfaceFn = void* (*)(); // SteamClient(), SteamUser(), SteamNetworking(), ...

    // ISteamClient, "SteamClient014" (methods 0-12 are the same from 012 to 021).
    class ISteamClient014
    {
    public:
        virtual HSteamPipe CreateSteamPipe() = 0;                                             // 0
        virtual bool BReleaseSteamPipe(HSteamPipe pipe) = 0;                                 // 1
        virtual HSteamUser ConnectToGlobalUser(HSteamPipe pipe) = 0;                          // 2
        virtual HSteamUser CreateLocalUser(HSteamPipe* pipe, int accountType) = 0;            // 3
        virtual void ReleaseUser(HSteamPipe pipe, HSteamUser user) = 0;                       // 4
        virtual void* GetISteamUser(HSteamUser user, HSteamPipe pipe, const char* version) = 0; // 5
        virtual void* GetISteamGameServer(HSteamUser user, HSteamPipe pipe, const char* version) = 0; // 6
        virtual void SetLocalIPBinding(uint32_t ip, uint16_t port) = 0;                       // 7
        virtual void* GetISteamFriends(HSteamUser user, HSteamPipe pipe, const char* version) = 0; // 8
        virtual void* GetISteamUtils(HSteamPipe pipe, const char* version) = 0;               // 9
        virtual void* GetISteamMatchmaking(HSteamUser user, HSteamPipe pipe, const char* version) = 0; // 10
        virtual void* GetISteamMatchmakingServers(HSteamUser user, HSteamPipe pipe, const char* version) = 0; // 11
        virtual void* GetISteamGenericInterface(HSteamUser user, HSteamPipe pipe, const char* version) = 0; // 12
    };

    // ISteamUser, "SteamUser017".
    class ISteamUser017
    {
    public:
        virtual HSteamUser GetHSteamUser() = 0;           // 0
        virtual bool BLoggedOn() = 0;                     // 1
        virtual uint64_t* GetSteamID(uint64_t* out) = 0;  // 2: returns CSteamID (hidden return pointer)
    };

    // ISteamNetworking, "SteamNetworking005": the old P2P API (deprecated, still served).
    enum P2PSend : int
    {
        kP2PSendUnreliable = 0,       // up to 1200 bytes
        kP2PSendUnreliableNoDelay = 1,
        kP2PSendReliable = 2,
        kP2PSendReliableWithBuffering = 3,
    };

    class ISteamNetworking005
    {
    public:
        virtual bool SendP2PPacket(uint64_t steamIdRemote, const void* data, uint32_t size, P2PSend send,
                                   int channel) = 0;                                                     // 0
        virtual bool IsP2PPacketAvailable(uint32_t* size, int channel) = 0;                              // 1
        virtual bool ReadP2PPacket(void* dest, uint32_t capacity, uint32_t* size, uint64_t* steamIdRemote,
                                   int channel) = 0;                                                     // 2
        virtual bool AcceptP2PSessionWithUser(uint64_t steamIdRemote) = 0;                               // 3
        virtual bool CloseP2PSessionWithUser(uint64_t steamIdRemote) = 0;                                // 4
        virtual bool CloseP2PChannelWithUser(uint64_t steamIdRemote, int channel) = 0;                   // 5
        virtual bool GetP2PSessionState(uint64_t steamIdRemote, void* state) = 0;                        // 6
        virtual bool AllowP2PPacketRelay(bool allow) = 0;                                                // 7
    };

    // P2PSessionRequest_t (callback 1202): someone sent us a packet and we have no session with them.
    inline constexpr int kP2PSessionRequestCallback = 1202;
    // P2PSessionConnectFail_t (callback 1203).
    inline constexpr int kP2PSessionConnectFailCallback = 1203;

    // ---- SteamNetworkingSockets types (steamnetworkingtypes.h; 8-byte packing on Windows) ----

    inline constexpr int kIdentityTypeSteamId = 16; // k_ESteamNetworkingIdentityType_SteamID

    // SteamNetworkingIdentity is declared under pack(1) in the SDK (so it has alignment 1 inside other
    // structs); SteamNetworkingMessage_t under the default Windows callback packing, 8.
#pragma pack(push, 1)
    struct SteamNetworkingIdentity
    {
        int32_t type = 0;   // ESteamNetworkingIdentityType
        int32_t size = 0;   // bytes of the union used
        union
        {
            uint64_t steamId64;
            char raw[128];
        };

        SteamNetworkingIdentity() : steamId64(0) {}
        static SteamNetworkingIdentity FromSteamId(uint64_t id)
        {
            SteamNetworkingIdentity i;
            i.type = kIdentityTypeSteamId;
            i.size = 8;
            i.steamId64 = id;
            return i;
        }
    };
#pragma pack(pop)

#pragma pack(push, 8)
    struct SteamNetworkingMessage
    {
        void* data;                       // 0x00
        int32_t size;                     // 0x04
        uint32_t connection;              // 0x08 HSteamNetConnection
        SteamNetworkingIdentity peer;     // 0x0C
        int64_t connectionUserData;       // 0x98
        int64_t timeReceived;             // 0xA0 SteamNetworkingMicroseconds
        int64_t messageNumber;            // 0xA8
        void (*freeData)(SteamNetworkingMessage* message); // 0xB0
        void (*release)(SteamNetworkingMessage* message);  // 0xB4
        int32_t channel;                  // 0xB8
        int32_t flags;                    // 0xBC
        int64_t userData;                 // 0xC0
        uint16_t lane;                    // 0xC8
        uint16_t pad;
    };
#pragma pack(pop)

    static_assert(sizeof(SteamNetworkingIdentity) == 136, "SteamNetworkingIdentity layout");
    static_assert(offsetof(SteamNetworkingMessage, peer) == 0x0C, "SteamNetworkingMessage layout");
    static_assert(offsetof(SteamNetworkingMessage, connectionUserData) == 0x98, "SteamNetworkingMessage layout");
    static_assert(offsetof(SteamNetworkingMessage, release) == 0xB4, "SteamNetworkingMessage layout");
    static_assert(offsetof(SteamNetworkingMessage, channel) == 0xB8, "SteamNetworkingMessage layout");
    static_assert(sizeof(SteamNetworkingMessage) == 0xD0, "SteamNetworkingMessage layout");

    // Send flags (k_nSteamNetworkingSend_*).
    inline constexpr int kSendUnreliable = 0;
    inline constexpr int kSendNoNagle = 1;
    inline constexpr int kSendNoDelay = 4;
    inline constexpr int kSendReliable = 8;
    inline constexpr int kSendAutoRestartBrokenSession = 32;

    inline constexpr int kResultOK = 1; // EResult k_EResultOK

    // ISteamNetworkingMessages, "SteamNetworkingMessages002".
    class ISteamNetworkingMessages002
    {
    public:
        virtual int SendMessageToUser(const SteamNetworkingIdentity& remote, const void* data, uint32_t size,
                                      int sendFlags, int remoteChannel) = 0;                              // 0
        virtual int ReceiveMessagesOnChannel(int localChannel, SteamNetworkingMessage** out, int max) = 0; // 1
        virtual bool AcceptSessionWithUser(const SteamNetworkingIdentity& remote) = 0;                     // 2
        virtual bool CloseSessionWithUser(const SteamNetworkingIdentity& remote) = 0;                      // 3
        virtual bool CloseChannelWithUser(const SteamNetworkingIdentity& remote, int localChannel) = 0;    // 4
        virtual int GetSessionConnectionInfo(const SteamNetworkingIdentity& remote, void* info,
                                             void* quickStatus) = 0;                                       // 5
    };

    // SteamNetworkingMessagesSessionRequest_t (callback 1251): one SteamNetworkingIdentity, the sender.
    inline constexpr int kMessagesSessionRequestCallback = 1251;
    inline constexpr int kMessagesSessionFailedCallback = 1252;
    using MessagesSessionRequestFn = void (*)(const SteamNetworkingIdentity* request);

    // ISteamNetworkingUtils, "SteamNetworkingUtils004" (InitRelayNetworkAccess is an inline helper
    // that calls CheckPingDataUpToDate(1e10f)).
    inline constexpr int kConfigScopeGlobal = 1;
    inline constexpr int kConfigTypeInt32 = 1;
    inline constexpr int kConfigTypePtr = 5;
    inline constexpr int kConfigCallbackMessagesSessionRequest = 204; // FnSteamNetworkingMessagesSessionRequest, global
    inline constexpr int kConfigCallbackMessagesSessionFailed = 205;

    class ISteamNetworkingUtils004
    {
    public:
        virtual void* AllocateMessage(int size) = 0;                 // 0
        virtual int GetRelayNetworkStatus(void* details) = 0;        // 1
        virtual void Unused2() = 0;                                  // 2 GetLocalPingLocation
        virtual void Unused3() = 0;                                  // 3 EstimatePingTimeBetweenTwoLocations
        virtual void Unused4() = 0;                                  // 4 EstimatePingTimeFromLocalHost
        virtual void Unused5() = 0;                                  // 5 ConvertPingLocationToString
        virtual void Unused6() = 0;                                  // 6 ParsePingLocationString
        virtual bool CheckPingDataUpToDate(float maxAgeSeconds) = 0; // 7
        virtual void Unused8() = 0;                                  // 8 GetPingToDataCenter
        virtual void Unused9() = 0;                                  // 9 GetDirectPingToPOP
        virtual void Unused10() = 0;                                 // 10 GetPOPCount
        virtual void Unused11() = 0;                                 // 11 GetPOPList
        virtual int64_t GetLocalTimestamp() = 0;                     // 12
        virtual void Unused13() = 0;                                 // 13 SetDebugOutputFunction
        virtual void Unused14() = 0;                                 // 14 GetIPv4FakeIPType
        virtual void Unused15() = 0;                                 // 15 GetRealIdentityForFakeIP
        virtual bool SetConfigValue(int value, int scope, intptr_t scopeObject, int dataType, const void* arg) = 0; // 16
    };

    // ISteamNetworkingSockets, "SteamNetworkingSockets012": only RunCallbacks (method 41), which
    // calls the function-pointer callbacks set with SetConfigValue on the calling thread.
    class ISteamNetworkingSocketsRunCallbacks
    {
    public:
#define ENHANCED_UNUSED_VIRTUAL(n) virtual void Unused##n() = 0;
        ENHANCED_UNUSED_VIRTUAL(0) ENHANCED_UNUSED_VIRTUAL(1) ENHANCED_UNUSED_VIRTUAL(2) ENHANCED_UNUSED_VIRTUAL(3)
        ENHANCED_UNUSED_VIRTUAL(4) ENHANCED_UNUSED_VIRTUAL(5) ENHANCED_UNUSED_VIRTUAL(6) ENHANCED_UNUSED_VIRTUAL(7)
        ENHANCED_UNUSED_VIRTUAL(8) ENHANCED_UNUSED_VIRTUAL(9) ENHANCED_UNUSED_VIRTUAL(10) ENHANCED_UNUSED_VIRTUAL(11)
        ENHANCED_UNUSED_VIRTUAL(12) ENHANCED_UNUSED_VIRTUAL(13) ENHANCED_UNUSED_VIRTUAL(14) ENHANCED_UNUSED_VIRTUAL(15)
        ENHANCED_UNUSED_VIRTUAL(16) ENHANCED_UNUSED_VIRTUAL(17) ENHANCED_UNUSED_VIRTUAL(18) ENHANCED_UNUSED_VIRTUAL(19)
        ENHANCED_UNUSED_VIRTUAL(20) ENHANCED_UNUSED_VIRTUAL(21) ENHANCED_UNUSED_VIRTUAL(22) ENHANCED_UNUSED_VIRTUAL(23)
        ENHANCED_UNUSED_VIRTUAL(24) ENHANCED_UNUSED_VIRTUAL(25) ENHANCED_UNUSED_VIRTUAL(26) ENHANCED_UNUSED_VIRTUAL(27)
        ENHANCED_UNUSED_VIRTUAL(28) ENHANCED_UNUSED_VIRTUAL(29) ENHANCED_UNUSED_VIRTUAL(30) ENHANCED_UNUSED_VIRTUAL(31)
        ENHANCED_UNUSED_VIRTUAL(32) ENHANCED_UNUSED_VIRTUAL(33) ENHANCED_UNUSED_VIRTUAL(34) ENHANCED_UNUSED_VIRTUAL(35)
        ENHANCED_UNUSED_VIRTUAL(36) ENHANCED_UNUSED_VIRTUAL(37) ENHANCED_UNUSED_VIRTUAL(38) ENHANCED_UNUSED_VIRTUAL(39)
        ENHANCED_UNUSED_VIRTUAL(40)
#undef ENHANCED_UNUSED_VIRTUAL
        virtual void RunCallbacks() = 0; // 41
    };

    // ---- Lobbies and invites (#176): SDK 1.29 isteammatchmaking.h, isteamfriends.h, isteamutils.h -------
    // The game's old steam_api.dll exports SteamMatchmaking(), SteamFriends() and SteamUtils(), which
    // return these versions. CSteamID arguments go by value (u64); methods returning a CSteamID use a
    // hidden return pointer (declared as an explicit first argument, like ISteamUser017::GetSteamID).
    // SteamAPICall_t (u64) comes back in edx:eax.
    using SteamApiCall = uint64_t;

    enum LobbyType : int
    {
        kLobbyTypePrivate = 0, // only invitees can join (the only type co-op ever creates)
        kLobbyTypeFriendsOnly = 1,
        kLobbyTypePublic = 2,
        kLobbyTypeInvisible = 3,
    };

    // ISteamMatchmaking, "SteamMatchMaking009" (methods 0-35; no overloads).
    class ISteamMatchmaking009
    {
    public:
#define ENHANCED_UNUSED_VIRTUAL(n) virtual void Unused##n() = 0;
        ENHANCED_UNUSED_VIRTUAL(0) ENHANCED_UNUSED_VIRTUAL(1) ENHANCED_UNUSED_VIRTUAL(2) ENHANCED_UNUSED_VIRTUAL(3)
        ENHANCED_UNUSED_VIRTUAL(4) ENHANCED_UNUSED_VIRTUAL(5) ENHANCED_UNUSED_VIRTUAL(6) ENHANCED_UNUSED_VIRTUAL(7)
        ENHANCED_UNUSED_VIRTUAL(8) ENHANCED_UNUSED_VIRTUAL(9) ENHANCED_UNUSED_VIRTUAL(10) ENHANCED_UNUSED_VIRTUAL(11)
        ENHANCED_UNUSED_VIRTUAL(12)
#undef ENHANCED_UNUSED_VIRTUAL
        virtual SteamApiCall CreateLobby(LobbyType type, int maxMembers) = 0;                              // 13 -> LobbyCreated_t
        virtual SteamApiCall JoinLobby(uint64_t lobby) = 0;                                                // 14 -> LobbyEnter_t
        virtual void LeaveLobby(uint64_t lobby) = 0;                                                       // 15
        virtual bool InviteUserToLobby(uint64_t lobby, uint64_t user) = 0;                                 // 16 (a friend who knocked)
        virtual int GetNumLobbyMembers(uint64_t lobby) = 0;                                                // 17
        virtual uint64_t* GetLobbyMemberByIndex(uint64_t* out, uint64_t lobby, int index) = 0;             // 18
        virtual const char* GetLobbyData(uint64_t lobby, const char* key) = 0;                             // 19
        virtual bool SetLobbyData(uint64_t lobby, const char* key, const char* value) = 0;                 // 20
        virtual int GetLobbyDataCount(uint64_t lobby) = 0;                                                 // 21
        virtual void Unused22() = 0;                                                                       // 22 GetLobbyDataByIndex
        virtual bool DeleteLobbyData(uint64_t lobby, const char* key) = 0;                                 // 23
        virtual const char* GetLobbyMemberData(uint64_t lobby, uint64_t user, const char* key) = 0;        // 24
        virtual void SetLobbyMemberData(uint64_t lobby, const char* key, const char* value) = 0;           // 25
        virtual void Unused26() = 0;                                                                       // 26 SendLobbyChatMsg
        virtual void Unused27() = 0;                                                                       // 27 GetLobbyChatEntry
        virtual bool RequestLobbyData(uint64_t lobby) = 0;                                                 // 28
        virtual void Unused29() = 0;                                                                       // 29 SetLobbyGameServer
        virtual void Unused30() = 0;                                                                       // 30 GetLobbyGameServer
        virtual bool SetLobbyMemberLimit(uint64_t lobby, int max) = 0;                                     // 31
        virtual int GetLobbyMemberLimit(uint64_t lobby) = 0;                                               // 32
        virtual bool SetLobbyType(uint64_t lobby, LobbyType type) = 0;                                     // 33
        virtual bool SetLobbyJoinable(uint64_t lobby, bool joinable) = 0;                                  // 34
        virtual uint64_t* GetLobbyOwner(uint64_t* out, uint64_t lobby) = 0;                                // 35
    };

    // FriendGameInfo_t (Windows packing 8): the game a friend plays, from Steam's local cache.
#pragma pack(push, 8)
    struct FriendGameInfo
    {
        uint64_t gameId;      // CGameID: bits 0-23 the app id, 24-31 the type (0 = app)
        uint32_t gameIp;
        uint16_t gamePort;
        uint16_t queryPort;
        uint64_t lobby;       // CSteamID
    };
#pragma pack(pop)
    static_assert(sizeof(FriendGameInfo) == 24, "FriendGameInfo_t is 24 bytes");

    // ISteamFriends, "SteamFriends014" (methods 0-39 of SDK 1.29).
    class ISteamFriends014
    {
    public:
        virtual const char* GetPersonaName() = 0;                       // 0
        virtual void Unused1() = 0;                                     // 1 SetPersonaName
        virtual void Unused2() = 0;                                     // 2 GetPersonaState
        virtual int GetFriendCount(int flags) = 0;                      // 3 (k_EFriendFlagImmediate = 4)
        virtual uint64_t* GetFriendByIndex(uint64_t* out, int index, int flags) = 0; // 4: CSteamID (hidden return pointer)
        virtual void Unused5() = 0;                                     // 5 GetFriendRelationship
        virtual void Unused6() = 0;                                     // 6 GetFriendPersonaState
        virtual const char* GetFriendPersonaName(uint64_t user) = 0;    // 7
        virtual bool GetFriendGamePlayed(uint64_t user, FriendGameInfo* out) = 0; // 8
#define ENHANCED_UNUSED_VIRTUAL(n) virtual void Unused##n() = 0;
        ENHANCED_UNUSED_VIRTUAL(9) ENHANCED_UNUSED_VIRTUAL(10) ENHANCED_UNUSED_VIRTUAL(11)
        ENHANCED_UNUSED_VIRTUAL(12) ENHANCED_UNUSED_VIRTUAL(13) ENHANCED_UNUSED_VIRTUAL(14) ENHANCED_UNUSED_VIRTUAL(15)
        ENHANCED_UNUSED_VIRTUAL(16) ENHANCED_UNUSED_VIRTUAL(17) ENHANCED_UNUSED_VIRTUAL(18) ENHANCED_UNUSED_VIRTUAL(19)
        ENHANCED_UNUSED_VIRTUAL(20) ENHANCED_UNUSED_VIRTUAL(21) ENHANCED_UNUSED_VIRTUAL(22) ENHANCED_UNUSED_VIRTUAL(23)
        ENHANCED_UNUSED_VIRTUAL(24) ENHANCED_UNUSED_VIRTUAL(25) ENHANCED_UNUSED_VIRTUAL(26)
#undef ENHANCED_UNUSED_VIRTUAL
        virtual void ActivateGameOverlayInviteDialog(uint64_t lobby) = 0; // 27
#define ENHANCED_UNUSED_VIRTUAL(n) virtual void Unused##n() = 0;
        ENHANCED_UNUSED_VIRTUAL(28) ENHANCED_UNUSED_VIRTUAL(29) ENHANCED_UNUSED_VIRTUAL(30) ENHANCED_UNUSED_VIRTUAL(31)
        ENHANCED_UNUSED_VIRTUAL(32) ENHANCED_UNUSED_VIRTUAL(33) ENHANCED_UNUSED_VIRTUAL(34) ENHANCED_UNUSED_VIRTUAL(35)
        ENHANCED_UNUSED_VIRTUAL(36)
#undef ENHANCED_UNUSED_VIRTUAL
        virtual bool SetRichPresence(const char* key, const char* value) = 0;        // 37 (value "" deletes the key)
        virtual void Unused38() = 0;                                                 // 38 ClearRichPresence
        virtual const char* GetFriendRichPresence(uint64_t user, const char* key) = 0; // 39
    };

    // ISteamUtils, "SteamUtils007" (methods 0-17).
    class ISteamUtils007
    {
    public:
#define ENHANCED_UNUSED_VIRTUAL(n) virtual void Unused##n() = 0;
        ENHANCED_UNUSED_VIRTUAL(0) ENHANCED_UNUSED_VIRTUAL(1) ENHANCED_UNUSED_VIRTUAL(2) ENHANCED_UNUSED_VIRTUAL(3)
        ENHANCED_UNUSED_VIRTUAL(4) ENHANCED_UNUSED_VIRTUAL(5) ENHANCED_UNUSED_VIRTUAL(6) ENHANCED_UNUSED_VIRTUAL(7)
        ENHANCED_UNUSED_VIRTUAL(8)
#undef ENHANCED_UNUSED_VIRTUAL
        virtual uint32_t GetAppID() = 0;                                                                    // 9
        virtual void Unused10() = 0;                                                                        // 10
        virtual bool IsAPICallCompleted(SteamApiCall call, bool* failed) = 0;                               // 11
        virtual int GetAPICallFailureReason(SteamApiCall call) = 0;                                         // 12
        virtual bool GetAPICallResult(SteamApiCall call, void* result, int size, int callbackId, bool* failed) = 0; // 13
        virtual void Unused14() = 0;                                                                        // 14
        virtual void Unused15() = 0;                                                                        // 15
        virtual void Unused16() = 0;                                                                        // 16
        virtual bool IsOverlayEnabled() = 0;                                                                // 17
    };

    // Callback and call-result structs (Windows packing 8).
    inline constexpr int kGameOverlayActivatedCallback = 331;   // { u8 active } (SDK 1.29)
    inline constexpr int kGameLobbyJoinRequestedCallback = 333; // { CSteamID lobby, CSteamID friend }
    inline constexpr int kGameRichPresenceJoinRequestedCallback = 337; // { CSteamID friend; char connect[256] }
    inline constexpr int kLobbyEnterCallback = 504;
    inline constexpr int kLobbyCreatedCallback = 513;
    inline constexpr uint32_t kChatRoomEnterSuccess = 1;
    inline constexpr uint32_t kChatRoomEnterFull = 4;
#pragma pack(push, 8)
    struct GameOverlayActivated
    {
        uint8_t active;
    };
    struct GameRichPresenceJoinRequested
    {
        uint64_t friendId;
        char connect[256];
    };
    static_assert(sizeof(GameRichPresenceJoinRequested) == 264, "GameRichPresenceJoinRequested_t is 264 bytes");
    struct GameLobbyJoinRequested
    {
        uint64_t lobby;
        uint64_t friendId;
    };
    struct LobbyEnter
    {
        uint64_t lobby;         // 0x00
        uint32_t permissions;   // 0x08
        bool locked;            // 0x0C
        uint32_t response;      // 0x10 EChatRoomEnterResponse (1 = success)
    };
    struct LobbyCreated
    {
        int32_t result;         // 0x00 EResult (1 = OK)
        uint64_t lobby;         // 0x08
    };
#pragma pack(pop)
    static_assert(sizeof(GameLobbyJoinRequested) == 16, "GameLobbyJoinRequested_t layout");
    static_assert(sizeof(LobbyEnter) == 24 && offsetof(LobbyEnter, response) == 0x10, "LobbyEnter_t layout");
    static_assert(sizeof(LobbyCreated) == 16 && offsetof(LobbyCreated, lobby) == 8, "LobbyCreated_t layout");

    // ---- steam_api.dll callbacks ----------------------------------------------------------

    // CCallbackBase as the old steam_api.dll calls it. MSVC puts the two Run overloads of the SDK
    // class in reverse order, so the call-result Run comes first; the names here are distinct so GCC
    // keeps the same order.
    class CallbackBase
    {
    public:
        virtual void RunCallResult(void* param, bool ioFailure, uint64_t apiCall) = 0; // 0
        virtual void RunCallback(void* param) = 0;                                     // 1
        virtual int GetCallbackSizeBytes() = 0;                                        // 2

        uint8_t callbackFlags = 0; // k_ECallbackFlagsRegistered = 1, GameServer = 2
        int callbackId = 0;
    };
    inline constexpr uint8_t kCallbackFlagsRegistered = 1;

    using RegisterCallbackFn = void (*)(CallbackBase* callback, int id);
    using UnregisterCallbackFn = void (*)(CallbackBase* callback);
}
