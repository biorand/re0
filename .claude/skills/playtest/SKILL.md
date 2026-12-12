---
name: playtest
description: Play a generated seed in the real game (Windows, tools/ harness and door-sweep bot) to prove it is beatable, turning every crash or stuck state into a filed bug. Use when asked to play, finish, walk or test a seed in game, or to check that a door-randomized route can be completed.
---

# Playtest a seed in game

A playtest proves a seed can be played from its start room to its end room in the real game. It also turns every crash and every **stuck** state into a bug report precise enough for another agent to fix without seeing the game.

Harness setup, warps and the debug menu: [`tools/README.md`](../../../tools/README.md) and the wiki [Workflow](https://github.com/biorand/re0/wiki/Workflow), [Bot](https://github.com/biorand/re0/wiki/Bot) and [Debug Menu](https://github.com/biorand/re0/wiki/Debug-Menu) pages.

## Steps

1. **Route.** Generate the seed with `--spoiler-json`. Take the route from the offline `PlaythroughChecker` (test project) run on the seed's door map and key placements. Write the route down as door moves (`room/door -> target`) and pickups (`room/index item`). Done when every move from the start room to the end room is listed.
2. **Boot.** Install the seed and start a new game on Normal with `-TankControls`. For the bot channel, write `biorand-debug.ini` with `bot=1` again before every boot, because `boot-new-game.ps1 -Warp` deletes it when it exits. Start the bot only after the seed's start sequence has finished; before that, the loader's pending warp moves the character mid-walk. Done when the loader log shows the start room and the character can be controlled.
3. **Walk.** Go through the route move by move with the door-sweep bot (`tools/bot`), using the harness where the bot has no plan. Confirm each door against the loader log `room=` line and a screenshot, and confirm each key is where the spoiler says and opens what it should. Done when the end room is reached, or a step fails. A warp or inventory edit past a step is allowed, but list it as not played.
4. **Clean up.** Uninstall the seed and stop the game.

## Bug protocol

Every bot or harness call runs under a hard timeout: 120 s per door, 60 s per pickup. Watch every call for these two states:

- **Crash:** any one of these:
  - re0hd.exe exits;
  - a `WerFault.exe` process or "stopped working" dialog appears (the dialog keeps re0hd.exe alive, so a check for process exit alone misses the crash);
  - the window reports Not Responding;
  - frames stop advancing for 60 s;
  - a new Application event log 1000/1001/1002 entry names re0hd.exe.

  Check these during long scripted runs such as `verify-seed.ps1` too, not only during bot calls. Before every launch, arm full dumps with WER LocalDumps for `re0hd.exe` (`DumpType=2`) or `procdump -e -ma -w re0hd`, and keep them armed until the game is closed.
- **Stuck:** the game runs but makes no progress. Any one of these counts:
  - the same door or action has been pressed more than 3 times;
  - the same message has been visible for 30 s with no room change;
  - the position hasn't changed for 60 s while inputs are being sent;
  - the bot reports `stuck: true` or `Error`;
  - a call goes over its timeout.

  Kill the call the moment it is stuck.

For each crash or stuck state, write `out/crash-reports/<crash|stuck>-<N>-<room>-<time>.md` containing:
- seed and config, repo commit, bot commit and loader `dinput8.dll` hash;
- the place: room, entry, door or action, character, position, and the last 3 rooms;
- for a crash, the faulting module, offset and exception code (Application event log 1000/1001) and the dump path;
- for a stuck state, the snapshot UI fields (`MessageVisible`, `ChoiceCount`) and the bot trace lines that show the repetition;
- the last ~80 lines of `biorand.log`, screenshots, the exact command, and a minimal repro.

Then recover and retry the step once.

If the same kind of problem happens twice in a row at the same place, the step is **blocked**:
1. Search for an existing issue with `gh issue list --search`. If there's none, file one with `gh issue create --assignee @me --label bug`, plus `area:infra` for the bot or harness, or `area:loader` / `area:doors` for the game or the mod. Put both reports in the body.
2. Uninstall the seed and stop the game.
3. End the run with `CRASH-ISSUE: <url>` or `STUCK-ISSUE: <url>` as the first line.

The orchestrating agent then starts a fix agent on that issue and reruns the playtest from the blocked step after the fix lands. Problems at different places don't block the run; report each one and continue.

## Report

The first line is `REACHED-END: yes`, `REACHED-END: no`, `CRASH-ISSUE: <url>` or `STUCK-ISSUE: <url>`. Then:
- each route step marked as played, warped or failed;
- wrong door destinations, sealed doors that opened and missing keys, each with its log lines and screenshot;
- the list of report files.
