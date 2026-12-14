#pragma once

// The Steam datagram link (steam_link.cpp): co-op packets to a SteamID through the Steam client.
// See transport.h and the wiki page Co-op-Network, section Steam.

#include "transport.h"

#include <memory>

namespace enhanced::coop::net
{
    // A link for config (link = Steam). Null, after logging why, when the config can't work (a
    // guest without peer_steamid, an id that is not an individual account).
    std::unique_ptr<IDatagramLink> CreateSteamLink(const Config& config, Endpoint::LogFn log);

    // Game thread, every frame (coop::OnLateFrame): registers the steam_api.dll session-request
    // callbacks once the Steam link is up. The old steam_api.dll keeps its callbacks in an unlocked
    // map that SteamAPI_RunCallbacks walks on the game thread, so they are registered from it.
    void SteamGameThreadTick();

    // The game is about to shut Steam down (SteamAPI_Shutdown, M19): our steam_api.dll callbacks are
    // unregistered and no Steam link touches Steam again (call after net::Stop; a link still running
    // only drops what it would send or receive). Game thread.
    void SteamShutdown();
}
