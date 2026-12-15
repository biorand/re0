#pragma once

// Co-op invites (#176): the lobby behind them (lobby.cpp). Game thread only.
//
//   steam  The game's own Steam (its old steam_api.dll): a PRIVATE lobby of two (only invitees can join;
//          never friends-only or public), its data (invite.h), member data for the guest's answer,
//          GameLobbyJoinRequested_t (333) for invites accepted while the game runs.
//   local  Tests on one PC without Steam (lobby=local in enhanced-debug.ini's [coop]): the "lobby" is a set of files
//          in a folder (lobby_dir), the network is UDP on 127.0.0.1. The same join logic runs on top;
//          only the transport of the lobby data differs. The bot's CoopTest 9 stands in for callback 333.

#include "invite.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace enhanced::coop::lobby
{
    struct EnterResult
    {
        uint64_t lobby = 0;
        bool ok = false;
        bool full = false;
        uint32_t response = 0; // Steam's EChatRoomEnterResponse (1 ok, 3 not allowed, 4 full); local: the same codes

        invite::EnterResponse Kind() const
        {
            return ok ? invite::EnterResponse::Ok : full ? invite::EnterResponse::Full : invite::EnterResponse::NotAllowed;
        }
    };

    class ILobby
    {
    public:
        virtual ~ILobby() = default;

        virtual const char* Kind() const = 0;
        // The backend can be used (Steam: the game has initialised Steam).
        virtual bool Ready() = 0;
        virtual uint64_t Self() = 0;
        // A name for the boxes (Steam: the persona name; never logged).
        virtual std::string NameOf(uint64_t id) = 0;
        virtual std::string SelfName() = 0;

        // Our own lobby: created by Update once Ready (and while wanted), 0 before.
        virtual void Update(uint64_t now) = 0;
        virtual uint64_t Own() const = 0;
        // Leave our own lobby (this PC becomes a guest) / allow it again.
        virtual void SetOwnWanted(bool wanted) = 0;
        // Its members other than us, with their member state.
        virtual std::vector<invite::Member> Members() = 0;
        // Steam's overlay invite dialog for our lobby (never sends anything by itself).
        virtual bool OpenInviteDialog() = 0;
        // The friends list's "Invite to Play" for our lobby (rich presence connect_private, invite.h): set
        // while `on` and our lobby is open, deleted otherwise. Steam calls only on a change. Local: nothing.
        virtual void SetPrivateConnect(bool on) = 0;
        // The knock (invite.h): a guest that wasn't let in names the lobby in its rich presence
        // enhanced_knock (0 = none; Steam calls only on a change). Knocks: the friends whose knock names
        // our lobby (call while a friend can join; it looks once a second, Steam only while our
        // connect_private is set, and only at friends playing this game). Admit: their lobby invite,
        // once the host's player said Yes (invite::KnockGate).
        virtual bool CanKnock() const = 0;
        virtual void SetKnock(uint64_t lobby) = 0;
        virtual std::vector<uint64_t> Knocks(uint64_t now) = 0;
        virtual bool Admit(uint64_t id) = 0;
        // Steam: logged on (checked once a second by Update) / ISteamUtils::IsOverlayEnabled. Local: true / false.
        virtual bool LoggedOn() = 0;
        virtual bool OverlayEnabled() = 0;

        // Someone else's lobby.
        virtual void Enter(uint64_t lobby) = 0;
        // True once, with the result of the last Enter.
        virtual bool PollEnter(EnterResult& out) = 0;
        virtual invite::LobbyInfo Info(uint64_t lobby) = 0;
        virtual void SetMemberState(uint64_t lobby, invite::MemberState state) = 0;
        virtual void Leave(uint64_t lobby) = 0;

        // The game is closing (M19, before SteamAPI_Shutdown): leaves our own lobby and the one we entered,
        // deletes the rich presence we set (Steam would drop it anyway). Nothing calls Steam after this.
        virtual void Shutdown() = 0;
    };

    // ourLoader / protocol go into our lobby's data.
    std::unique_ptr<ILobby> CreateSteamLobby(const std::string& ourLoader, uint32_t protocol);
    // dir: the shared folder; name: shown to the other player; port: the UDP port a host listens on.
    // inviteOnly: entering needs a lobby invite, as a private Steam lobby (tests the knock).
    std::unique_ptr<ILobby> CreateLocalLobby(const std::wstring& dir, const std::string& name, uint16_t port,
                                             const std::string& ourLoader, uint32_t protocol, bool inviteOnly);

    // Steam's GameLobbyJoinRequested_t (333): our own callback registration and the game's handler
    // (0x682680, hooked) both queue here; the glue drains it every frame.
    struct Request
    {
        uint64_t lobby = 0;
        uint64_t friendId = 0;
        const char* source = "";
    };
    void PushRequest(const Request& r);
    bool PopRequest(Request& out);
    // Registers our callbacks for 333 and GameRichPresenceJoinRequested_t (337: the friends list's
    // "Invite to Play" accepted while the game runs; its connect string names the lobby). Once; game
    // thread, after the game's SteamAPI_Init.
    bool RegisterJoinCallback();
    // Registers our callback for GameOverlayActivated_t (331; the game has none), to log whether Steam's
    // overlay opened after we asked for the invite dialog. Game thread, once.
    bool RegisterOverlayCallback();
    // True once per overlay change, with active = the overlay is open now.
    bool PopOverlayChange(bool& active);
    // Replaces the game's own 333 handler (0x682680) so it neither requests the lobby's data nor sets its
    // MT Framework join flags; the request comes here instead.
    bool HookGameJoinHandler();
    // M19: before SteamAPI_Shutdown: our callbacks (333, 337, 331) are unregistered from steam_api.dll.
    void UnregisterCallbacks();
}
