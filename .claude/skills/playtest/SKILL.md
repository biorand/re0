---
name: playtest
description: Play a generated seed in the real game (Windows, tools/ harness and door-sweep bot) to prove it is beatable, turning every crash or stuck state into a filed bug. Use when asked to play, finish, walk or test a seed in game, or to check that a door-randomized route can be completed.
---

# Playtest a seed in game

**Needs biorand/re0#124** (branch `t3/bot-v0-door-sweep`): `tools/bot/Bot`, `boot-new-game.ps1 -TankControls`, `BootScreens.ps1`, the `stuck:` / `Error` door results and the `verify-seed.ps1` circuit breaker exist only there until it merges. On a checkout without them (`tools/bot/Bot` missing), stop and report `needs #124`; don't improvise. Once biorand/re0#174 (boot a new game through the bot channel) merges, it replaces the pixel menu walking in `boot-new-game.ps1`; follow the updated `tools/README.md` for the boot step then.

A playtest proves a seed can be played from its start room to its end room in the real game. It also turns every crash and every **stuck** state into a bug report precise enough for another agent to fix without seeing the game.

Harness setup, warps and the debug menu: [`tools/README.md`](../../../tools/README.md) and the wiki [Workflow](https://github.com/biorand/re0/wiki/Workflow), [Bot](https://github.com/biorand/re0/wiki/Bot) and [Debug Menu](https://github.com/biorand/re0/wiki/Debug-Menu) pages.

## Shared machine rules

Other agents use the same game folder and the same `re0hd.exe`. In PowerShell 7, with `RE0_GAME_DIR` set and `Import-Module ./tools/Re0Harness.psm1`:

1. **Take the game lock.** The lock is the folder `E:\Projects\Mods\Biorand\re0-game.lock`, with `owner.txt` inside. `New-Item -ItemType Directory <lock>` fails if it exists, so only one agent gets it. Write your agent or thread name, the time, the seed and, once the game runs, its PID to `owner.txt`. If the folder exists, read its `owner.txt`, then stop and report who holds it. Don't delete someone else's lock, even if it looks stale; report that instead. Remove the lock last, in a `finally`, and only when `owner.txt` names you.
2. **Check the machine is yours.** While holding the lock, if `Get-Re0Process` finds an `re0hd.exe`, or the game folder already has any of `dinput8.dll`, `mods\`, `biorand-debug.ini` or `biorand.log`, it isn't yours. Stop and report. Don't `Stop-Re0` it, don't uninstall it.
3. **Stop the game by its own PID only.** Right after your boot, take the PID of the `re0hd.exe` you started (`(Get-Re0Process).Id`; step 2 showed none was running before, so it is yours) and write it to `owner.txt`. Stop it with `$p = Get-Process -Id $gamePid; [void]$p.CloseMainWindow(); if (-not $p.WaitForExit(15000)) { $p.Kill() }`. `Stop-Re0` takes no PID and closes the first `re0hd.exe` it finds, so call it only when `(Get-Re0Process).Id` equals your PID.
4. **Don't touch the Steam save.** `LoadSlot` and `SaveSlot` overwrite a slot, and on `staging` `LoadSlot` starts a new game over the slot (biorand/re0#95; the fix, #127, isn't merged). Don't call either unless `data0.bin` was copied to `out/` first and you restore it afterwards.

## Launch rules

- **Announce launches.** Before any run that launches the game more than once (`verify-seed.ps1` with `-DoorSweep`, a retry loop, a multi-step route), say what will launch and how many times. Cap a batch at 3 launches (pass `-DoorSweepLaunches 3`; its default is 6) unless the user agreed to more.
- **Read the output after every launch.** Read the console output of the command and the newest `biorand.log` in the game folder (`Get-Re0Log -Tail 80`) before the next action. A boot step that threw, a missing `room=` line or an `error` line decides what comes next, not the exit code alone.
- **Two identical failures in a row: stop.** Two consecutive launches that fail the same way (same boot step, same room, same kind of failure) end the batch. Diagnose before launching again, then fix, then relaunch. At most 3 fix cycles for one problem; after the third, report it as blocked.
- **Check before you call it a crash.** The harness closing the game (`-Close`, `Stop-Re0`, the boot's `trap`) or killing it mid-movie is not a crash. Call it a crash only when the Application event log has a 1000/1001 entry naming `re0hd.exe`, a `WerFault.exe` appeared, or a new dump exists in `out\crash-dumps` (or `%LOCALAPPDATA%\CrashDumps`). Name the evidence in the report.

## Steps

1. **Route.** Generate the seed with `dotnet run --project src/biorand-re0 -- generate --seed <n> -i $env:RE0_GAME_DIR -o out/biorand-re0-<n>.zip --spoiler-json`. `PlaythroughChecker` is a test helper (`test/BioRand.RE0.Tests/PlaythroughChecker.cs`), and nothing runs it on one seed's spoiler. Write a scratch test (not committed) that loads the spoiler JSON, builds the placements and door targets, calls `PlaythroughChecker.Run` and prints its `Log`; if that is not worth the time, read the route from the spoiler's `doors` and `items` by hand. Write the route down as door moves (`room/door -> target`) and pickups (`room/index item`). Done when every move from the start room to the end room is listed.
2. **Install the seed.** The seed zip holds `dinput8.dll` and `mods\biorand.zip` at its top level. After the shared machine rules pass:
   ```powershell
   Add-Type -AssemblyName System.IO.Compression.FileSystem
   [IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path out/biorand-re0-<n>.zip).Path, $env:RE0_GAME_DIR)
   ```
   This is what `verify-seed.ps1` does, but `verify-seed.ps1` also walks every room, so use it only when you want its report (`-DoorSweepOnly -DoorSweepRooms <rooms> -DoorSweepLaunches 3`). Done when `dinput8.dll` and `mods\biorand.zip` are in the game folder.
3. **Boot.** Write the bot option, then boot a new game on Normal with tank controls, keeping the seed's start room in mind:
   ```powershell
   Set-Re0Debug -Bot
   ./tools/boot-new-game.ps1 -TankControls                    # no warp: plays the seed's start sequence
   ./tools/boot-new-game.ps1 -TankControls -Warp <room>:<entry>   # warp to a route step instead
   ```
   `Set-Re0Debug -Bot` writes `bot=1`; `-Warp` keeps that line and deletes `biorand-debug.ini` when the script exits, so run `Set-Re0Debug -Bot` again before every boot. Start the bot only after the seed's start sequence has finished (`start: ... warping to` and then `room=` in the loader log); before that, the loader's pending warp moves the character mid-walk. Read the console and `biorand.log` (launch rules). Done when the log shows the start room and the character can be controlled.
4. **Walk.** Go through the route move by move with the door-sweep bot, one door per call so each call can be timed out:
   ```powershell
   dotnet run --project tools/bot/Bot -c Release -- door-sweep --doors <room>/<door> --spoiler out/biorand-re0-<n>-spoiler.json --out out/playtest-<n>/door-sweep --trace out/playtest-<n>/door-sweep/trace.txt
   ```
   `--doors` takes `room/door` ids (comma separated); `--rooms` sweeps whole rooms. The bot warps to the room entry, steers to the door, presses F and checks the room and entry against the spoiler. Exit code 0 is a good door, 1 a broken door (wrong room or entry, softlock) or aborted sweep, 2 a usage error, 3 a request to restart the game and rerun with `--resume <door-sweep.json>`. Use the harness (`Send-Re0Key`, `Send-Re0DebugAction GiveItem` / `SetFlag`) where the bot has no plan. Confirm each door against the loader log `room=` line and a screenshot (`Save-Re0Screenshot`), and confirm each key is where the spoiler says and opens what it should. Done when the end room is reached, or a step fails. A warp or inventory edit past a step is allowed, but list it as not played.
5. **Clean up.** Always, in a `finally`: stop the game by its own PID, copy `biorand.log` into `out/playtest-<n>/`, remove `dinput8.dll`, `mods` (it holds the loader's `mods\.cache`), `biorand-debug.ini` and `biorand.log` from the game folder with `Remove-Item -Recurse -Force`, remove the dump key you created, then release the lock.

## Bug protocol

Every bot or harness call runs under a hard timeout: 120 s per door, 60 s per pickup. Start it with `$p = Start-Process dotnet -ArgumentList ... -PassThru -NoNewWindow`, then `if (-not $p.WaitForExit(120000)) { Stop-Process -Id $p.Id -Force }`. Watch every call for these two states:

- **Crash:** any one of these:
  - re0hd.exe exits and the harness didn't close it (see "Check before you call it a crash");
  - a `WerFault.exe` process or "stopped working" dialog appears (the dialog keeps re0hd.exe alive, so a check for process exit alone misses the crash);
  - the window reports Not Responding;
  - frames stop advancing for 60 s;
  - a new Application event log 1000/1001/1002 entry names re0hd.exe.

  Check these during long scripted runs such as `verify-seed.ps1` too, not only during bot calls. Before every launch, arm full dumps for `re0hd.exe`:
  - If the shell is elevated (`[Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole('Administrator')`), create `HKLM:\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\re0hd.exe` with `DumpType=2` (REG_DWORD), `DumpFolder=<repo>\out\crash-dumps` (REG_EXPAND_SZ) and `DumpCount=3`. The key is machine-wide and full dumps are hundreds of MB each. Delete the key in clean-up if you created it, and delete dumps you don't attach to a report.
  - If it isn't elevated, run `procdump -e -ma -w re0hd out\crash-dumps` and don't try to elevate.

  Keep them armed until the game is closed.
- **Stuck:** the game runs but makes no progress. Any one of these counts:
  - the same door or action has been attempted more than 3 times. This counts door or action attempts, not message pages: the bot can press through up to `MaxMessagePresses` (24) message pages on one door, and a call that is paging through dialogue isn't stuck;
  - the same message has been visible for 30 s with no room change;
  - the position hasn't changed for 60 s while inputs are being sent;
  - the bot reports `stuck: true` or `Error`;
  - a call goes over its timeout.

  Kill the call the moment it is stuck.

For each crash or stuck state, write `out/crash-reports/<crash|stuck>-<N>-<room>-<time>.md` containing:
- seed and config, repo commit, bot commit and loader `dinput8.dll` hash. Seed and config come from `config.json` inside `mods\biorand.zip` in the seed zip (`biorand-re0.json` in seeds made before #147; the seed's start room is in `mod.ini`);
- the place: room, entry, door or action, character, position, and the last 3 rooms;
- for a crash, the faulting module, offset and exception code (Application event log 1000/1001) and the dump path;
- for a stuck state, the snapshot UI fields `MessageVisible`, `MessagePhase`, `RequestChoice` and `ChoiceCount` (all in `ConvertFrom-Re0Snapshot`; `ChoiceCount` stays at 2 after a Yes/No prompt closes, so read it together with `MessagePhase` and `RequestChoice`) and the bot trace lines that show the repetition;
- the last ~80 lines of `biorand.log`, screenshots, the exact command, and a minimal repro.

**Recover**, then retry the step once. Never recover by loading the save:
1. Stop the game by its own PID.
2. `Set-Re0Debug -Bot`, then `./tools/boot-new-game.ps1 -TankControls -Warp <room>:<entry>` with the room and entry of the failed step.
3. Re-apply the route state with `Send-Re0DebugAction GiveItem` and `SetFlag` (or `Set-Re0Debug -Give`) for the keys and flags the route has set so far.
4. List the step as warped in the report.

If the same kind of problem happens twice in a row at the same place, the step is **blocked**:
1. Search for an existing issue with `gh issue list --search`. If one exists, add both reports to it as a comment, so the second failure is recorded there. If there's none, file one with `gh issue create --assignee @me --label bug`, plus `area:infra` for the bot or harness, or `area:loader` / `area:doors` for the game or the mod. Put both reports in the body.
2. Clean up (step 5): uninstall the seed, stop the game by its own PID, release the lock.
3. End the run with `CRASH-ISSUE: <url>` or `STUCK-ISSUE: <url>` as the first line.

The playtest agent never starts a fix agent. The orchestrating agent starts one on that issue and reruns the playtest from the blocked step after the fix lands, so there is one fix run per issue. Problems at different places don't block the run; report each one and continue.

## Report

The first line is `REACHED-END: yes`, `REACHED-END: no`, `CRASH-ISSUE: <url>` or `STUCK-ISSUE: <url>`. Then:
- each route step marked as played, warped or failed;
- how many launches the run used;
- wrong door destinations, sealed doors that opened and missing keys, each with its log lines and screenshot;
- the list of report files.
