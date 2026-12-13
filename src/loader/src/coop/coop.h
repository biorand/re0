#pragma once

#include <windows.h>

#include "config.h"

#include <cstdint>
#include <string>
#include <vector>

namespace biorand::coop
{
    // Multi-instance support (instance.cpp): installed from DllMain when co-op is on.
    void InstallInstanceHooks(HMODULE exe);

    // Reads <game>\biorand-coop.ini (config.cpp; iniPath null when there is none) and then the
    // command line's co-op switches (CoopArgsToIni: --host / --join / --name, which win), from
    // DllMain when either is there. Enabled() is true from then on.
    void LoadConfig(const wchar_t* iniPath, const std::string& commandLineIni = {}, const std::vector<std::string>& commandLineWarnings = {});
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
    // M16: a frame of a running (not paused) inventory or map: the synced step of a playable frame.
    void SyncOnLiveMenu();
    // The other player's GameOver arrived and waits for a playable frame here.
    bool SyncRemoteGameOverPending();
    // Messages waiting in the sync and enemy inboxes (M16 measurements, BiorandDebugState).
    size_t SyncInboxCount();
    size_t EnemyInboxCount();
    const char* SyncStatus();
    // Queue and container sizes for the once-a-minute health line (coop.cpp).
    void SyncHealth(char* out, size_t size);
    void EnemyHealth(char* out, size_t size);
    void StoryHealth(char* out, size_t size);
    bool SyncActive();
    // For BiorandDebugState (debug_state.h): the join state (sync_glue Join) and the new-game follow state.
    int SyncJoinState();
    int SyncNewGameState();
    // M14: a followed new game's opening plays here (newgame_sync.h): Esc is a skip vote (story_glue.cpp
    // filters it and reports it here).
    bool SyncInOpening();
    void SyncOpeningEsc(uint32_t now);
    // Debug menu: the guest asks the host for a hard resync; a flag flipped on this PC only.
    void SyncRequestResync();
    void SyncDesyncTest(int flag);
    // Debug menu: drops a test item at the player's feet through the hooked sItemPut::put.
    void SyncDropTest();

    // The remote player's partner unit is driven by the network now (coop.cpp).
    bool PuppetDriven();
    // The room of the remote player's last state, or -1 (no connection / no recent state).
    int RemotePlayerRoom();
    // The remote player's last state says it spectates (PlayerState kStateSpectating).
    bool RemotePlayerSpectating();

    // Enemies and combat (enemy_glue.cpp, M5). All game thread.
    void InstallEnemyHooks();
    // Queues an enemy/combat message (0x1C0..0x1FF); false if `type` isn't one.
    bool EnemyQueueMessage(uint16_t type, const std::vector<uint8_t>& payload);
    // Playable frames while the shared state is synced; `localRoom` = sync::kNoRoom while loading.
    void EnemyOnPlayable(uint16_t localRoom);
    void EnemyOnEventFrame(int roomPhase, uint16_t localRoom);
    // EventProc 30 on the PC whose enemies are puppets: 1 = the owner has the room's first three arranged
    // enemies dead, 0 = not yet, -1 = not ours to say (no puppets there: the game's own test).
    int EnemyEventProcDead(uint16_t room);
    // The sync session ended (disconnect, new connection, a load): puppets become AI again.
    void EnemyReset(const char* why);
    // Player damage (+0x88): -1 = not decided here, else the value to return.
    int EnemyPlayerDamage(void* unit, void* attacker, float* hitPos, uint32_t group, uint32_t index);
    // Owner: an enemy changed the puppet's grab phase or took life from it.
    void EnemyPuppetGrab(void* enemyUnit, uint32_t phase, int damage);
    const char* EnemyStatus();
    // A door or warp starts (sends the room's hand-off while its units are still loaded).
    void EnemyOnLocalLeave();
    // The room of this player (self) or the other one as the shared state knows it (scene +0x0C),
    // or -1.
    int SyncPlayerRoom(bool self);

    // Story (story_glue.cpp, M6): trigger authority, the cutscene barrier, story splits,
    // spectating, game over. All game thread.
    void InstallStoryHooks();
    // Queues a story message (0x200..0x23F); false if `type` isn't one.
    bool StoryQueueMessage(uint16_t type, const std::vector<uint8_t>& payload);
    void StoryOnPlayable();
    void StoryOnLateFrame();
    const char* StoryStatus();
    // For BiorandDebugState: story on, spectating, the barrier's stage and event.
    void StoryDebugFill(int& on, int& spectating, int& stage, int& kind, int& id);
    // Presses Esc here as a passed skip vote does (also in a background window).
    void StoryPressEsc(const char* why);
    // This PC's character is out of play: its player watches the other one (the controlled unit is
    // the other player's character, driven from its PlayerState; input is ignored).
    bool StorySpectating();
    // This PC spectates a split that deleted its character in single-player (SubDelete): the
    // character is deleted here too, and the split's end respawns it.
    bool StorySpectatorDeleted();
    // True once after a replayed trigger: the shared-state inbox waits a frame.
    bool StoryDeferSyncInbox();
    // Our player died: true if the story's GameOverPolicy sent it.
    bool StoryLocalDeath(uint8_t character);
    // A GameOver from the peer: 1 start the game over here, 0 nothing to do, -1 story off.
    int StoryRemoteGameOver(const std::vector<uint8_t>& payload);
    // The guest's TimeAttack timer only shows the host's (M8): it must not end the game here.
    bool StoryTimerFollows();
    // Skip vote: the DirectInput keyboard (debugmenu.cpp's GetDeviceState / GetDeviceData hooks)
    // goes through here. During a synced event Esc is this player's skip vote instead of a skip;
    // once the vote passes (both players, or the host's alone after 5 s) Esc is pressed on both PCs.
    void StoryFilterKeyboardState(uint32_t size, void* data);
    void StoryFilterKeyboardData(uint32_t objectSize, void* data, unsigned long* count, uint32_t cap, uint32_t flags);
    // The same for an XInput pad (debugmenu.cpp's XInputGetState hook): Start or Back is the vote.
    void StoryFilterPadButtons(uint32_t user, uint16_t* buttons);
    // The skip's Esc is being pressed: a failing Acquire / Poll / read counts as a success (the
    // window may be in the background; the other player's vote still skips here).
    bool StoryInjectingInput();
    // The status line says "only the host saves" for 5 s (a save refused on the guest).
    void StoryNoteOnlyHostSaves();
    // Test (bot CoopTest 1): the other player's trigger replays are dropped for `ms`, so this PC
    // has no script copy at the next event and plays it directly.
    void StoryTestDropReplays(uint32_t ms);
    // Test (bot CoopTest 6): skips the current event, movie or opening here. During a synced event or
    // the opening (Esc is a skip vote there) it is this player's vote, unless `force`; otherwise, and
    // with `force`, Esc goes in through the story's injection (what a passed vote presses).
    void StoryDebugSkip(bool force);
    // Test (bot CoopTest 8): the nearest live enemy hits our player or the other player's puppet through
    // the player's damage entry (the co-op routing included); group/index of pl_damage.inl's hit table.
    void EnemyDebugHit(bool ownPlayer, int group, int index);
    // Test (bot CoopTest 7): the inventory / map pause policy (0 the co-op rule, 1 always, 2 never).
    void MenuDebugPolicy(int policy);

    // Debug network tests (config.cpp; bot CoopTest 2-4, the F5 menu): change the simulated bad
    // network (impair.h), cut the link both ways for `ms` (a timeout after 10 s, as if a cable was
    // pulled; the link comes back after `ms`), or end the connection now (both games reconnect).
    void NetDebugImpair(uint32_t delayMs, uint32_t jitterMs, uint32_t lossPermyriad, bool reorder);
    void NetDebugCut(uint32_t ms);
    void NetDebugReset();
    // The simulated network for the status line ("" when none).
    const char* NetDebugText();
}
