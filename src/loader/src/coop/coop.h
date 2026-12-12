#pragma once

#include <windows.h>

#include "config.h"

#include <cstdint>
#include <vector>

namespace biorand::coop
{
    // Multi-instance support (instance.cpp): installed from DllMain when co-op is on.
    void InstallInstanceHooks(HMODULE exe);

    // Reads <game>\biorand-coop.ini (config.cpp), from DllMain when the file exists. Enabled() is
    // true from then on.
    void LoadConfig(const wchar_t* iniPath);
    bool Enabled();
    // The settings read by LoadConfig (defaults before it ran).
    const CoopConfig& GetConfig();
    // Starts the network when the ini has a role= (config.cpp). Runs once from the deferred init
    // (game code decrypted, mods loaded). exeBuild is the build string found in re0hd.exe.
    void StartNetwork(const char* exeBuild);

    // In-game side (coop.cpp). Needs decrypted game code (deferred init).
    void InstallGameHooks();
    // Game thread, every frame while a room is playable (cRoomPhaseMain::update hook).
    void OnRoomPlayable();
    // Game thread, late in every frame, in every game phase (sGameTool::move, debugmenu.cpp):
    // receives network messages and updates the status line.
    void OnLateFrame();
    // Game thread, around sSceneInfo::transition (0x61E2C0) from changeRoom: a door or a warp.
    void OnRoomTransition(int room, int entry, unsigned flags);
    void OnRoomTransitionDone();
    // The puppet's weapon was changed by someone else: DrivePuppet sets the remote one again.
    void PuppetWeaponReset();

    // Shared world state (sync_glue.cpp, M2). All game thread.
    void InstallSyncHooks();
    // Queues a sync message (0x180..0x1BF); false if `type` isn't one.
    bool SyncQueueMessage(uint16_t type, const std::vector<uint8_t>& payload);
    void SyncOnLateFrame();
    void SyncOnPlayable();
    const char* SyncStatus();
    bool SyncActive();
    // Debug menu: the guest asks the host for a hard resync; a flag flipped on this PC only.
    void SyncRequestResync();
    void SyncDesyncTest(int flag);
    // Debug menu: drops a test item at the player's feet through the hooked sItemPut::put.
    void SyncDropTest();
}
