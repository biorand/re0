#pragma once

#include <windows.h>

#include "config.h"

#include <cstdint>
#include <string>
#include <vector>

namespace game::chara
{
    class uCharaBase;
    class uPlayerBase;
}

namespace enhanced::coop
{
    // Multi-instance support (instance.cpp): installed from DllMain for a session from the command
    // line or with a [coop] section in enhanced-debug.ini.
    void InstallInstanceHooks(HMODULE exe);

    // Tests (save_redirect.cpp): save_file=<path> in enhanced-debug.ini's [coop] makes data0.bin that local file. From
    // DllMain, after the config. SaveRedirected: it is on (this game's save file is its own, not the shared one).
    void InstallSaveRedirect(HMODULE exe);
    bool SaveRedirected();
    // Whether data0.bin exists for this PC (ISteamRemoteStorage FileExists, or the save_file= test file): 1 yes, 0 no,
    // -1 no storage interface.
    int SaveFileExists();

    // From DllMain, always (config.cpp): the [coop] section of enhanced-debug.ini (debugIniPath; null
    // or a missing file = none) and then the command line's session (CoopArgsToSettings: --host /
    // --join / --name / --steam, which win). Logs which co-op source is active. Returns true when
    // several games may run on this PC (a command-line session, or a [coop] section).
    bool LoadConfig(const wchar_t* debugIniPath, const std::string& commandLine = {}, const std::vector<std::string>& commandLineWarnings = {});
    // Co-op is on: a session, or an in-game key in enhanced-debug.ini's [coop] (experiments).
    bool Enabled();
    // The settings read by LoadConfig (defaults before it ran).
    const CoopConfig& GetConfig();
    // Starts the network for a session from the command line (config.cpp; nothing otherwise). Runs
    // once from the deferred init (game code decrypted, mods loaded). exeBuild is the build string
    // found in re0hd.exe.
    void StartNetwork(const char* exeBuild);

    // In-game side (coop.cpp). Needs decrypted game code (deferred init).
    void InstallGameHooks();
    // Game thread, every frame while a room is playable (cRoomPhaseMain::update hook).
    void OnRoomPlayable();
    // Game thread, late in every frame, in every game phase (sGameTool::move, debugmenu.cpp):
    // receives network messages and updates the status line.
    void OnLateFrame();
    // A menu is open in a session: player 1's keys stay out of the players' own logic (the think, the Action triggers,
    // the room's menu keys) and the loader's readers of them.
    bool MenuPadBlocked();
    // Game thread, around sSceneInfo::transition (0x61E2C0) from changeRoom: a door or a warp.
    void OnRoomTransition(int room, int entry, unsigned flags);
    void OnRoomTransitionDone();
    // The puppet's weapon was changed by someone else: DrivePuppet sets the remote one again.
    void PuppetWeaponReset();
    // Wears weapon on unit (one of this PC's two characters) as the inventory does: its chara resource loaded first, so
    // its effects (the molotov's flame) and its motions work (weapon_load.h). asInventory: it ends as the inventory's Equip
    // does for our own player (dispWeapon, resetWeaponAnim). The test wear (CoopTest 41) uses it.
    void WearLocalLoaded(::game::chara::uPlayerBase* unit, uint32_t weapon, const char* who, bool asInventory);

    // Shared world state (sync_glue.cpp, M2). All game thread.
    void InstallSyncHooks();
    // Queues a sync message (0x180..0x1BF); false if `type` isn't one.
    bool SyncQueueMessage(uint16_t type, const std::vector<uint8_t>& payload);
    void SyncOnLateFrame();
    void SyncOnPlayable();
    // M16: a frame of a running (not paused) inventory or map: the synced step of a playable frame.
    void SyncOnMenu(bool worldRunning);
    // The players' arrange nodes into the room lists of the rooms their units are in (parked units stay), as before a capture.
    void SyncFixPlayerNodes(const char* why);
    // The other player's GameOver arrived and waits for a playable frame here (or a menu's frame).
    bool SyncRemoteGameOverPending();
    // Starts that game over now (a playable frame, or an open menu's: M16). `where` ends the log line.
    void SyncStartRemoteGameOver(const char* where);
    // Messages waiting in the sync and enemy inboxes (M16 measurements, EnhancedDebugState).
    size_t SyncInboxCount();
    size_t EnemyInboxCount();
    // Hold to swap: the sync inbox's count of messages queued so far (a ticket), and whether every message queued up to
    // that ticket has been applied or dropped (a swap message waits for the shared state that came before it).
    uint64_t SyncInboxTicket();
    bool SyncInboxPassed(uint64_t ticket);
    const char* SyncStatus();
    // Queue and container sizes for the once-a-minute health line (coop.cpp).
    void SyncHealth(char* out, size_t size);
    void EnemyHealth(char* out, size_t size);
    void StoryHealth(char* out, size_t size);
    bool SyncActive();
    // For EnhancedDebugState (debug_state.h): the join state (sync_glue Join) and the new-game follow state.
    int SyncJoinState();
    int SyncNewGameState();
    // M14: a followed new game's opening plays here (newgame_sync.h): Esc is a skip vote (story_glue.cpp
    // filters it and reports it here).
    bool SyncInOpening();
    void SyncOpeningEsc(uint32_t now);
    bool SyncCaptionOwnsEsc();
    void SyncCaptionEsc();
    // Hold to swap characters (coop.cpp, swap.h; 16 Dec 2026). The character this session plays changes live (config.cpp;
    // the host stays the host), and each part follows: the bags' owners (sync_glue), the story's splits and game over
    // (story_glue), the enemies' hits and states (enemy_glue).
    void SetSessionCharacter(PlayerCharacter character);
    // A swap message (swap::SwapMessage 0x196..0x198); false if `type` isn't one.
    bool SwapQueueMessage(uint16_t type, const std::vector<uint8_t>& payload);
    // Test (bot CoopTest 30): the switch-character button is held for `ms` as if pressed (0 lets it go).
    void SwapDebugHold(uint32_t ms);
    // The shared state is in step for a swap; else why not.
    bool SyncSwapReady(const char*& why);
    // The bags' owners flip (after SetSessionCharacter). False if a bag change is in flight (nothing changed).
    bool SyncSwapCharacters();
    // 0 the story lets the players swap now, 1 an event holds or plays, 2 a split's roles keep a character in place.
    int StorySwapBlocked();
    void StorySetLocalCharacter(uint8_t character); // 1 Rebecca, 2 Billy
    void EnemySetLocalCharacter(uint8_t character); // 1 Rebecca, 2 Billy
    // Debug menu: the guest asks the host for a hard resync; a flag flipped on this PC only.
    void SyncRequestResync();
    void SyncDesyncTest(int flag);
    // Debug menu: drops a test item at the player's feet through the hooked sItemPut::CreateItem.
    void SyncDropTest();

    // The remote player's partner unit is driven by the network now (coop.cpp).
    bool PuppetDriven();
    // `unit` is hidden by the loader: the puppet while the remote player is in another room, or this
    // player's own character while it spectates (coop.cpp).
    bool PlayerUnitParked(const ::game::chara::uCharaBase* unit);
    // Where the other player really is while the puppet is parked because that player is in
    // another room (not spectating, not out of play): its room, base room (the sArrange list) and
    // its position relative to that room's origin, the way an arrange record stores it. False
    // otherwise. The captures put the puppet's node there (sync_glue.cpp, FixPlayerNodes).
    struct RemotePlace
    {
        int room = -1;
        int listRoom = -1;
        float pos[3] = {};
        float yaw = 0;
    };
    bool RemotePlayerElsewhere(RemotePlace& out);
    // Where the other player was when its states stopped in another room (its puppet still parked here), while a new
    // connection (its rejoin) has sent no state yet: a join's capture puts its character there.
    bool RemotePlayerLastPlace(RemotePlace& out);
    // The other player is in a door transition (PlayerState kStateDoor): where it goes (a base room), its model and
    // direction as it started, and the base room it leaves.
    struct RemoteDoorInfo
    {
        int room = -1;
        int entry = 0;
        int model = 0;
        int direction = 0;
        int fromRoom = -1;
    };
    bool RemoteDoor(RemoteDoorInfo& out);
    // This player's own character, parked below the floor while it spectates: true puts it at its place
    // (above the park) for a capture, false back below. False if none is parked.
    bool SpectatorParkForCapture(bool atPlace);
    // The room of the remote player's last state, or -1 (no connection / no recent state).
    int RemotePlayerRoom();
    // The base room (SceneInfo +0x08, what InRoomCheck compares) of the remote player's last state, or -1.
    int RemotePlayerListRoom();
    // The remote player's last state says it spectates (PlayerState kStateSpectating).
    bool RemotePlayerSpectating();
    // ... away (kStateAway, spectate.h Away): its own character is parked where it left it, not the AI's to run.
    bool RemotePlayerAway();

    // Spectating the other player wherever it is (spectate.h Away; 17 Dec 2026), for code: a wait for the other player
    // to come (a door both must go through together), the story's waits (dm0b T5 to dm02 T5: Billy waits while Rebecca
    // is in dm02). While started, this player spectates the other one: in one room the camera follows it; apart this PC
    // follows it through any number of doors, our own character kept where it was (parked, no AI, the other PC hides
    // it). When the other player comes into our character's room the follow ends there and the camera watch goes on.
    // SpectateStop: back to our character (a warp back into its room first, if this PC shows another one). Start again
    // only changes the label. `label`: printf-style, at most one %s for the other player's name, printable ASCII, at
    // most 40 characters, e.g. "Waiting for %s to reunite"; null or anything else: "Spectating %s". The label breathes
    // like the spectating label. Starting waits for a playable moment (our character not hurt, no script camera).
    void SpectateStart(const char* label);
    void SpectateStop();
    // Started by SpectateStart and not stopped yet.
    bool SpectateStarted();
    // This PC spectates the other player now for the button's watch or a SpectateStart (in one room or following it).
    bool SpectateActive();
    // The remote player's think state and action in its last state (PlayerState); false (0, 0) without one.
    bool RemotePlayerThink(uint8_t& state, uint8_t& sub);
    // The remote player's motion (PlayerState motion0, the unit's +0x4A4 with its bank) in its last state; false (0xFFFF)
    // without one.
    bool RemotePlayerMotion(uint16_t& motion);
    // Owner: an enemy here asks whether the other player's puppet struggles this frame (puppet_struggle.h):
    // one of the remote player's struggle presses, if one waits.
    bool PuppetStruggles();
    // The weight of the puppet's struggle (uEnemyBase::getLeverCheckConutBias for the remote player); `cerberusPin`:
    // asked from a Cerberus pin's other-target path (halved in Danger).
    float PuppetStruggleWeight(float padWeight, bool cerberusPin);
    // The remote player's struggle presses received so far.
    uint32_t PuppetStrugglesReceived();
    // The remote player's think state and sub from its last state (false: no state, or it spectates).
    bool RemoteThinkState(int& state, int& sub);

    // Enemies and combat (enemy_glue.cpp, M5). All game thread.
    void InstallEnemyHooks();
    // Combat effects (effect_glue.cpp). Game thread.
    void InstallEffectHooks();
    void EffectLogSummary(); // effect_log's totals (with the enemy stats line)
    void EffectOnHitEffect(const std::vector<uint8_t>& payload);   // a received HitEffect (0x1D6)
    void EffectOnEffectSpawn(const std::vector<uint8_t>& payload); // a received EffectSpawn (0x1D7)
    // An enemy for HitEffect: its arrange slot and type in a room.
    struct EnemyEffectRef
    {
        uint16_t room;
        uint16_t slot;
        uint8_t type;
    };
    // (enemy_glue.cpp) unit: an arranged enemy this PC runs while the other player is in its room;
    // fromPeerHit: the hit being applied came from the other PC (EnemyHit).
    bool EnemyEffectSource(const void* unit, EnemyEffectRef& ref, bool& fromPeerHit);
    // (enemy_glue.cpp) The puppet unit of ref in our room (the other PC runs it), of the same type; null if none.
    void* EnemyEffectTarget(const EnemyEffectRef& ref);
    // (enemy_glue.cpp) The character (1 Rebecca, 2 Billy) of `unit` if it is our player or the other player's
    // puppet, else 0; and this PC's unit of a character (null if neither).
    uint32_t EnemyEffectCharOf(const void* unit);
    void* EnemyEffectPlayer(uint32_t character);
    // (enemy_glue.cpp) A combat message, reliable, out with the enemy sync's next flush.
    void EnemyPostCombat(uint16_t type, std::vector<uint8_t> payload);
    // Queues an enemy/combat message (0x1C0..0x1FF); false if `type` isn't one.
    bool EnemyQueueMessage(uint16_t type, const std::vector<uint8_t>& payload);
    // Playable frames while the shared state is synced; `localRoom` = sync::kNoRoom while loading.
    void EnemyOnPlayable(uint16_t localRoom);
    void EnemyOnEventFrame(int roomPhase, uint16_t localRoom);
    // EventProc 30 on the PC whose enemies are puppets: 1 = the owner has the room's first three arranged
    // enemies dead, 0 = not yet, -1 = not ours to say (no puppets there: the game's own test).
    int EnemyEventProcDead(uint16_t room);
    // EventProcWait 23 (pl18 T2) on the PC whose Queen Leech is a puppet: 1 = the owner's leech has HP < 2,
    // 0 = not (or no owner state yet), -1 = not ours to say (owner, or no leech: the game's own test).
    int EnemyEventProcLeechLow(uint16_t room);
    // The sync session ended (disconnect, new connection, a load): puppets become AI again.
    void EnemyReset(const char* why);
    // Player damage (+0x88): -1 = not decided here, else the value to return.
    int EnemyPlayerDamage(void* unit, void* attacker, float* hitPos, uint32_t group, uint32_t index);
    // Owner: an enemy changed the puppet's grab phase or took life from it.
    void EnemyPuppetGrab(void* enemyUnit, uint32_t phase, int damage);
    const char* EnemyStatus();
    // A door or warp starts (sends the room's hand-off while its units are still loaded).
    void EnemyOnLocalLeave();
    // The guest leaves the game to load the host's save record (a hard resync) while the session goes
    // on: if it runs its room's AI, the units' live states are kept and put back after the load (the
    // record builds them in their spawn state; sh2a's Centurion stayed inert on both PCs).
    void EnemyHoldForReload();
    // The room of this player (self) or the other one as the shared state knows it (scene +0x0C),
    // or -1.
    int SyncPlayerRoom(bool self);

    // Story (story_glue.cpp, M6): trigger authority, the cutscene barrier, story splits,
    // spectating, game over. All game thread.
    void InstallStoryHooks();
    // Queues a story message (0x200..0x23F); false if `type` isn't one.
    bool StoryQueueMessage(uint16_t type, const std::vector<uint8_t>& payload);
    void StoryOnPlayable();
    void StoryRemoteBgChangeFlag(uint16_t flag); // a flag the other player set that swaps a room's variant live
    void StoryOnLateFrame();
    const char* StoryStatus();
    // For EnhancedDebugState: story on, spectating, the barrier's stage and event.
    void StoryDebugFill(int& on, int& spectating, int& stage, int& kind, int& id);
    // Presses Esc here as a passed skip vote does (also in a background window).
    void StoryPressEsc(const char* why);
    void StoryPressKey(bool enter, const char* why); // Esc, or Enter (a message or a choice)
    // This PC's character is out of play: its player watches the other one (the controlled unit is
    // the other player's character, driven from its PlayerState; input is ignored).
    bool StorySpectating();
    // Only the story's split roles (StorySpectating also counts this player away: spectate.h Away).
    bool StorySplitSpectating();
    // This player is away (spectate.h Away, coop.cpp): it spectates (StorySpectating) and, while `following`, its PC
    // goes through the other player's doors with it, as a split's spectator does.
    void StorySetAway(bool away, bool following);
    // A together door (story_glue.cpp, Ted 17 Dec 2026): this player is held there (ready, or taken through by the other
    // player's run); the label: 0 none, 1 "Waiting for <name>", 2 "<name> is waiting for you"; a cancel press while ready.
    bool StoryDoorHeld();
    int StoryDoorLabel();
    void StoryDoorCancel(const char* why);
    // For the "Spectating" label (swap::LabelWanted): whether a story session exists, its roles' answer, and the
    // answer of the split roles the story flags give while connected with no story session (a resync, the join load).
    void StoryLabelInputs(bool& storyOn, bool& storySpectating, bool& flagsSpectating);
    // story_glue.cpp: with no other player connected, the character this PC plays alone (1 Rebecca, 2 Billy; -1
    // none): its own, unless the story's flags leave it waiting or spectating while the other one plays.
    int StorySoloCharacter();
    // This PC spectates a split that deleted its character in single-player (SubDelete): the
    // character is deleted here too, and the split's end respawns it.
    bool StorySpectatorDeleted();
    // This PC spectates before Billy's join: its character, once the story created it (tr08 T11 after
    // Demo 2), is the story's NPC there and stays where the game puts it (not parked).
    bool StorySpectatorIsStoryNpc();
    // The other player spectates while its character is out of the world (the basement fall: Rebecca is in
    // dm05 until Billy's rescue): its unit here stays hidden, with no AI.
    bool StoryPeerOutOfWorld();
    // No story session (the other player dropped or is still joining) in a split where this player
    // spectates and single-player has it play the other character, its own one the AI partner (the
    // Centurion's cage): the controlled unit stays the other character, the own one comes back where
    // the game put it.
    bool StorySoloPlaysOther();
    // This player spectates a split in which single-player keeps its character at a fixed place in
    // `baseRoom` (the Centurion's cage): that place and facing.
    bool StorySpectatorPlace(int baseRoom, float pos[3], float& yaw);
    // Host, right after capturing a record for the guest (join or resync): sends the trigger runs it is in
    // and the event ops they reached (RunsInProgress), ahead of the record, so the guest's load doesn't
    // play them again.
    void StorySendRunsInProgress();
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
    void StoryDebugRunTrigger(int index); // test: start trigger index of this player's room (bot CoopTest 19)
    // Test (bot CoopTest 6): skips the current event, movie or opening here. During a synced event or
    // the opening (Esc is a skip vote there) it is this player's vote, unless `force`; otherwise, and
    // with `force`, Esc goes in through the story's injection (what a passed vote presses).
    void StoryDebugSkip(bool force);
    // Tests (bot CoopTest 43): presses DirectInput key dik here through the story's injection (state and buffered data).
    void StoryTestPressKey(uint8_t dik);
    // Tests (bot CoopTest 45): starts the options save (op 3, slot 0x15) as leaving the Options list with a change does.
    void SyncTestOptionsSave();
    // Tests (bot CoopTest 47): op 1 (a new, empty save file, a whole-file write), only with save_file= (the blank-mirror
    // guard's test).
    void SyncTestCreateSave();
    // The item box is one player's at a time (box_sync.h BoxLock; follow-ups, 16 Dec 2026). A save point that may open
    // it asks first: 1 this player has it (or no session), 0 the host's answer is awaited (ask again next frame), -1
    // the other player has it (with `note`, a note is shown; a typewriter's shows it at its choice). Heartbeat: a save point op still runs (the lock is given back 1.5 s
    // after the last one with no box open). Done: the save point ended (given back unless the box is open).
    int SyncBoxLockTry(bool note);
    void SyncBoxLockHeartbeat();
    void SyncBoxLockDone(const char* why);
    // Tests (bot CoopTest 46): opens the box as a box save point does, the lock first.
    void SyncTestBoxOpen();
    // Test (bot CoopTest 8): the nearest live enemy hits our player or the other player's puppet through
    // the player's damage entry (the co-op routing included); group/index of pl_damage.inl's hit table.
    void EnemyDebugHit(bool ownPlayer, int group, int index);
    // Test (bot CoopTest 16): our player hits enemy arrange slot `slot` (-1: the nearest live one in its room)
    // through the enemy's damage entry (vtable +0x8C, so the co-op routing runs as for a real shot): weapon id
    // `weapon` (HitInfo +0x04), distance band `level`, `melee` as the knife's HitInfo +0x14, `height` above its origin.
    void EnemyDebugShoot(int slot, int weapon, int level, bool melee, int height);
    // Test (bot CoopTest 17): our player's HP goes back to `set` on every playable frame where it is below `min`,
    // so a long fight never ends in a game over (the hits still show in the log); 0 0 turns it off.
    void EnemyDebugKeepHp(int min, int set, bool struggle);
    void EnemyDebugDrop(int slot, int dy);
    // Test (bot CoopTest 41): our player equips `item` as the inventory's Equip does: the item's slot in its bag (`amount`
    // of it added first, as a pickup places it, when it isn't there) becomes the equipped one (cBaggage::EquipWeapon), and
    // the weapon is loaded and worn as closing the inventory does (applyPlayerStatus). The bag and the hand always agree
    // (the bot's EquipSlot changes only the bag's equipped slot, not the weapon in the hand).
    void EffectDebugWear(int item, int amount);
    // Test (bot CoopTest 7): the inventory / map pause policy (0 the co-op rule, 1 always, 2 never).
    void MenuDebugPolicy(int policy);
    // Test (bot CoopTest 24): the single-player zap: control goes to the other character (both in this room). Refused
    // in a live session (co-op blocks the zap) and with the other character in another room.
    void DebugSwapCharacter();
    void DebugSetCostume(uint8_t costume);

    // ---- #176: Steam invites, a session started at runtime, the join freeze ----------------------------
    // config.cpp: the session a Steam invite (or the local test lobby) starts while the game runs.
    struct RuntimeSession
    {
        bool host = false;
        bool steam = true;          // Steam link to peerSteamId; else UDP on 127.0.0.1 (lobby=local)
        uint64_t peerSteamId = 0;   // Steam: guest = the host; host = the only guest that may connect
        std::string peerHost;       // UDP guest: the host's address
        uint16_t port = 0;          // UDP: the port
        std::string name;           // this player's name for the other player (Steam: persona; never logged)
        int character = 1;          // host: the character it plays (1 Rebecca, 2 Billy): the one it controls now
    };
    const char* LoaderVersionText();
    void SetExeBuild(const char* exeBuild);
    // --host / --join on the command line: a session set up by hand (invites are off).
    bool ExplicitSession();
    // The config read at boot (the invite keys; the same as GetConfig() until a runtime session goes live).
    const CoopConfig& FileConfig();
    // No explicit session and invites= isn't 0.
    bool InvitesWanted();
    // Starts only the network (nothing in the game changes): the other player may now connect. Live
    // already: restarts the network for a new peer of the same role.
    bool ArmRuntimeSession(const RuntimeSession& rs);
    void DisarmRuntimeSession(const char* why);
    // 0 none, 1 armed (network only), 2 live (Enabled(), the co-op hooks are in).
    int RuntimeSessionState();
    // The armed or live runtime session is the host's.
    bool RuntimeSessionHost();
    // M19: the live runtime session is over (its connection is gone for good): the game goes back to no
    // session, as before the first invite. The file's config again (single-player options: no character
    // forced, zapping, the partner's AI), the co-op patches out (RevertSessionPatches), the status line
    // hidden. The hooks stay but do nothing until a session goes live again (either role).
    void EndRuntimeSession(const char* why);
    // coop.cpp: the byte patches of a session (zap=0) out / in again; InstallGameHooks only patches once.
    void RevertSessionPatches();
    // coop.cpp, M19: this PC's characters are handed back after a drop: the partner is the AI and in play,
    // this player controls its own character (not spectating, nothing parked by co-op).
    bool CoopSoloSettled();
    // coop.cpp: the character this PC controls in its game now (1 Rebecca, 2 Billy), 0 when it isn't in a game
    // (the title, a load). What a host keeps when its session starts.
    int ControlledCharacterNow();
    // What a host keeps when its invite session starts: the controlled character, unless this game took the other one
    // only because it was alone in a split where its own waits (then its own: the joiner gets back the one it played).
    int OwnCharacterForSession();
    // Review finding 3: whether `unit` can play the remote packed motion (bank loaded, index below the
    // bank's count: the check of the game's own script op 0x579A90). False is logged (a few times per
    // `who`); 0xFFFF is never playable (callers skip it, or pass it on for layer 1, which it clears).
    bool RemoteMotionOk(const ::game::chara::uCharaBase* unit, uint16_t packed, const char* who);
    // The same for a weapon id (equipWeapon 0x50D870): 0..24.
    bool RemoteWeaponOk(uint32_t weapon, const char* who);
    // sync_glue.cpp, M19: the session ended: the role-bound state (the new-game follow) is made again.
    void SyncSessionEnded();
    // Every frame, session or not: puts back a save slot a join load borrowed once that load is over, and runs the
    // hand-back's reload (SyncReloadWithPartnerAt).
    void SyncSlotTick();
    // sync_glue.cpp, test session fixes: the session is over while the other player was in another room (its puppet
    // parked here): this game reloads itself with that character as the AI partner at `place` (through the title).
    // Game thread, a playable frame. False when it can't (the save manager is busy, not in a game).
    bool SyncReloadWithPartnerAt(const RemotePlace& place);
    // That reload runs (the characters aren't handed back yet).
    bool SyncSelfReloadBusy();
    // Guest: how long the host's record has waited for this game's title (its save step: "Loading content") or a
    // busy save manager; 0 when it doesn't wait. The invite glue backs out of the join after 45 s.
    uint64_t SyncLoadWaitMs();
    // A typewriter in a session (Test session fixes, 16 Dec 2026): reads the save file into the mirror first (the
    // save screen reads only its header). Called every frame from the save point's op (its script thread): 0 still
    // reading, 1 read (on the guest the save screen's execSave of one slot may write now), -1 failed.
    // SyncTypewriterEnd: the save point is over.
    int SyncTypewriterRead(const void* thread);
    void SyncTypewriterEnd();
    // The armed session's connection is up: its config becomes the game's (Enabled() from now on).
    bool GoLiveRuntimeSession();
    // M19: the game is closing (its SteamAPI_Shutdown, hooked in main.cpp; once): the network thread stops
    // (the other player is told we leave), the lobbies are left, our Steam callbacks unregistered, and no co-op
    // code calls Steam afterwards. Logs a "shutdown:" line. Any thread; the game calls it on its own.
    void OnGameExit(const char* why);
    // The guest of a live invite session quit its game (the pause menu's or the Options' Quit Game) and is on its title
    // (session feedback, 16 Dec 2026 evening, item 17): it leaves the session, as the host's game goes on alone. False
    // when there is no such session (the host; a session set up by the command line keeps it: its title rejoins).
    bool LeaveSessionAfterQuit();
    // invite_glue.cpp. DllMain: the command line (+connect_lobby <id>, a cold start from an invite).
    void InvitesSetCommandLine(const std::vector<std::string>& args);
    // Deferred init: the lobby, the hook of the game's callback-333 handler.
    void InvitesInit();
    bool InvitesOn();
    // Every frame (sGameTool::move), co-op on or not: the lobby, invites, the boxes, going live.
    void InviteOnLateFrame();
    // Bot CoopTest 9: exactly what callback 333 delivers; CoopTest 10: answer the open Yes/No.
    void InviteDebugRequest(uint64_t lobby, uint64_t friendId);
    void InviteDebugAnswer(bool yes);
    // Bot CoopTest 12: the join freeze on or off by itself (what it stops: sound, effects, movies).
    void InviteDebugFreeze(int mode); // 1 freeze, 0 unfreeze, 2 room hold on, 3 off
    // Test (bot CoopTest 13): Steam's overlay invite dialog for our lobby. Players invite from Steam's
    // friends list (Invite to Play); no key or menu opens it. Game thread. Opens it, or says why not in a
    // status box; both go to the log. True when opened.
    bool InviteOpenOverlay(const char* from);
    // A status box with `text` for `seconds` (the invite boxes' message box; dropped if it can't open now). Game thread.
    void InviteShowNote(const std::string& text, float seconds);
    // Test session fixes (16 Dec 2026). The game's message box is one of the invite flow's own boxes.
    bool InviteOwnBoxOpen();
    // Closes the game's message box if one is open and it isn't the invite flow's own (a box of the screen this
    // game leaves: the title's or the save screen's "Loading content" is closed only by that screen's next state,
    // so it stayed open in the game for good). True if one was closed. Game thread.
    bool CloseLeftoverGameBox(const char* why);
    // The join freeze (invite.h JoinFreeze). Host: a save record goes to the guest now (JoinHold is sent
    // at once, so call it before the record is sent). Guest: the host's record is loaded (first playable
    // frame). Messages JoinHold / JoinReady / JoinResume: true when `type` was one of them.
    void JoinHostBegin();
    void JoinGuestLoaded();
    bool JoinOnMessage(uint16_t type, const std::vector<uint8_t>& payload);
    bool JoinFrozen();
    bool JoinHoldPending();
    // Host: a live join is on (the record went out, this game plays on until the guest reports its load).
    bool JoinLivePending();
    // sync_glue.cpp: the area (0 other, 1 title, 2 aInGameStart, 3 game) and leaving our own game.
    int SyncArea();
    // Bot CoopTest 11: a New Game straight from an idle title screen (tests).
    void SyncDebugNewGame(int difficulty);
    // Bot CoopTest 25: the next hand-back reload's title counts as busy for `ms` from now (a title held in its save step).
    void SyncDebugHoldReload(uint32_t ms);
    // Bot CoopTest 49: the host's record capture fails as if its save manager were busy for `ms` from now.
    void SyncDebugBusyCapture(uint32_t ms);
    void SyncGoToTitle(const char* why);
    // The host resumed after a join: the guest's asks for its game that crossed the record are dropped.
    void SyncJoinResumed();

    // Debug network tests (config.cpp; bot CoopTest 2-4, the F5 menu): change the simulated bad
    // network (impair.h), cut the link both ways for `ms` (a timeout after 10 s, as if a cable was
    // pulled; the link comes back after `ms`), or end the connection now (both games reconnect).
    void NetDebugImpair(uint32_t delayMs, uint32_t jitterMs, uint32_t lossPermyriad, bool reorder);
    void NetDebugCut(uint32_t ms);
    void NetDebugReset();
    // The simulated network for the status line ("" when none).
    const char* NetDebugText();
}
