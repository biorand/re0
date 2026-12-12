# tools

In-game test harness for agents (Windows, PowerShell 7). See the wiki page
[Workflow](https://github.com/biorand/re0/wiki/Workflow#in-game-test-harness) for details.

```powershell
$env:RE0_GAME_DIR = '<Resident Evil 0 install folder>'
$env:RE0_SHOT_DIR = '<where screenshots go>'

# Boot to a new game on Normal and capture the first room, then close the game.
./tools/boot-new-game.ps1 -Walk -Close
# -TankControls picks Control Type Original in Game Setup (needed by the bot).

# Or drive the game step by step.
Import-Module ./tools/Re0Harness.psm1
Start-Re0
Send-Re0Key Esc
Save-Re0Screenshot title
Get-Re0Log -Tail 20
Stop-Re0
```

Without the Steam client, set `RE0_LAUNCHER` to an exe that starts the game instead (for example gbe_fork's
`steamclient_loader_x86.exe`). Setup, Defender, DirectX 9 runtime and first-start notes:
[Workflow § Without the Steam client](https://github.com/biorand/re0/wiki/Workflow#without-the-steam-client-windows).

### How the boot recognises a screen

`boot-new-game.ps1` sends a key only on a screen that `BootScreens.ps1` recognises in two frames in a row, and waits
for the screen to change after each key. Luma measured on 1280x720 captures (0-255, regions in `BootScreens.ps1`):

| Screen | Feature | Measured | Other screens at most |
|---|---|---|---|
| Save-icon notice | frame line at 20 % height, OK glyph | 171, 219 | 64 on a dark screen |
| Loading / Load successful | frame lines at 36 % and 62 %; OK glyph tells them apart | 171, 161; OK 24 / 219 | 64 on a dark screen |
| Main menu, difficulty | the selected row starts further left than the others | 199 in its row, 11 in the others | - |
| Title | copyright line, nothing below it | 174, 0 | room 152 below it |
| Game Setup | divider lines at 35 % and 52 % | 122, 122 | 51, 101 (movie) |
| Load Game (wrong screen) | header, Back prompt, dark gap | 227, 193, 7 | - |

The brightness of the logo area is not used: the white "Load successful" text gives 224 there. An unknown screen gets
one `Enter` after 10 s (`unknown screen, pressed Enter`); a screen that lasts 30 s fails the boot with a screenshot. The
Load Game screen is left with `Esc`, twice at most. A failed boot throws `boot: <step>: <reason>`. The last line counts
keyboard or mouse input that did not come from the script and how often the game lost the focus.

## Warping to a room

With the loader (`dinput8.dll`) in the game folder, `-Warp <room>:<entry>` starts a new game and then jumps to
that room the way a door does, so a test can start anywhere. It writes `<game>\biorand-debug.ini`, waits for the
loader's `room=<room>` log line, saves `warp-<room>.png` and deletes `biorand-debug.ini` again. In a seed with a start
room, the loader first warps through `pl0f` (the `mp05` movie, about 50 s) to the start room; the script waits for that
warp to land and only then for `debug: warp to <room>`.

```powershell
./tools/boot-new-game.ps1 -Warp tr05:0 -Close

# More options: F9 cycles through -WarpList, -Give puts one-slot items in Rebecca's bag.
Set-Re0Debug -WarpList 'tr02:0', 'tr05:0' -Give '43:1'   # then Start-Re0 / boot-new-game.ps1 -Warp ...
Clear-Re0Debug
```

`biorand-debug.ini` is for tests only: the loader reads it only from the game folder, never from a mod, and the
mod builder refuses to put it in a seed zip. See
[Loader](https://github.com/biorand/re0/wiki/Loader#debug-options-biorand-debugini).

## Debug menu

F5 always opens the loader's debug menu over the game, with or without `biorand-debug.ini`: room jump, save anywhere,
invincibility and an inventory editor. Arrow keys and Enter navigate, Esc goes back. Each action is logged with a
`debug menu:` line. See [Debug Menu](https://github.com/biorand/re0/wiki/Debug-Menu).

```powershell
Send-Re0Key F5                          # open
Send-Re0Key Down -Count 2; Send-Re0Key Enter   # Invincible: ON
Send-Re0Key F5                          # close
Wait-Re0Log 'debug menu: Invincibility on'
```

The cursor position on each page is kept while the game runs, so drive it from a known state (a fresh launch).

## verify-seed.ps1

Checks a seed in game, room by room: it installs the zip, warps through every room with randomized pickups or
enemy edits (F9 and `warp_list`), and compares the loader's `spawn:` log with the spoiler data. Crashes and rooms
that never become playable are reported with a screenshot, and the game is restarted for the remaining rooms. Two
launches in a row that fail the same way (the same boot step, or the same kind of failure) abort the run with exit
code 2 and the name of the failure, in the room checks and in the door sweep.
Afterwards the seed is uninstalled again. See
[Workflow](https://github.com/biorand/re0/wiki/Workflow#verifying-a-seed-in-game-toolsverify-seedps1).

```powershell
dotnet run --project src/biorand-re0 -- generate --seed 1234 -i $env:RE0_GAME_DIR -o out/biorand-re0-1234.zip --spoiler-json
./tools/verify-seed.ps1 -Seed out/biorand-re0-1234.zip            # report in out/verify-biorand-re0-1234/

# A seed from beta has no spoiler JSON: the script regenerates it from the zip's seed and config and checks
# that the regenerated loctbl.arc is identical. Its loader may predate the spawn log, so pass a local build.
./src/loader/build.ps1
./tools/verify-seed.ps1 -Seed biorand-re0-1234.zip -Loader artifacts/loader/Release/dinput8.dll
```

### Door sweep (Bot v0)

`-DoorSweep` adds a launch in which `tools/bot/Bot` walks through doors with the loader's bot channel: for each door
it warps to a room entry, steers Rebecca to the door's trigger zone over the room's walk grid (`data/rooms/`),
presses F and checks the room and entry she arrives in against the spoiler's door changes (vanilla targets for
unchanged doors). The rooms are the ones with door changes, else the checked rooms; `-DoorSweepRooms` picks them and
`-DoorSweepOnly` skips the item and enemy walk. Results go to `door-sweep/door-sweep.{json,md}` and into
`report.md` and `report.json`; a broken door makes the exit code 1. The launch sets `bot=1` and Control Type
Original (`boot-new-game.ps1 -TankControls`). The bot is built once (`dotnet build -c Release`) before the seed
is installed. With a seed start room (`start=` in `mod.ini`, or `start.ini` in older seeds), each launch waits for
the loader's `start: ... warping to` line and the `room=` line after it before the bot starts. When a door leaves
the game without control, softlocks, freezes or closes the game, the door gets a second attempt: the bot exits with
3 and the script restarts the game and resumes with the doors left, up to `-DoorSweepLaunches` launches (6).
Doors still left at the end make the exit code 1. See [Bot](https://github.com/biorand/re0/wiki/Bot).

```powershell
./tools/verify-seed.ps1 -Seed out/biorand-re0-1234.zip -DoorSweep
./tools/verify-seed.ps1 -Seed out/biorand-re0-1234.zip -DoorSweepOnly -DoorSweepRooms tr05,tr07
```

## bot

`tools/bot/Channel` is the client of the loader's bot pipe ([Bot Channel](https://github.com/biorand/re0/wiki/Bot-Channel)).
`tools/bot/Bot` is Bot v0, a door sweeper on top of it. It needs a running game with `bot=1` in
`biorand-debug.ini` and Control Type Original; `plan` needs neither and prints how each door would be reached.

```powershell
Set-Re0Debug -Bot; ./tools/boot-new-game.ps1 -TankControls
dotnet run --project tools/bot/Bot -c Release -- door-sweep --rooms tr05,tr07 --out out/door-sweep
dotnet run --project tools/bot/Bot -c Release -- door-sweep --doors tr05/0 --spoiler out/biorand-re0-1234-spoiler.json
dotnet run --project tools/bot/Bot -c Release -- door-sweep --rooms tr00,tr01 --out out/door-sweep --resume out/door-sweep/door-sweep.json --trace out/door-sweep/trace.txt
dotnet run --project tools/bot/Bot -c Release -- plan --all
dotnet run --project tools/bot/Bot -c Release -- measure --room tr02 --entry 0 --out out/movement
dotnet run --project tools/bot/Bot -c Release -- benchmark --report out/door-sweep/door-sweep.json --label after --append tools/bot/benchmarks.jsonl
dotnet run --project tools/bot/Bot -c Release -- route --spoiler out/biorand-re0-1234-spoiler.json
dotnet run --project tools/bot/Bot -c Release -- playthrough --spoiler out/biorand-re0-1234-spoiler.json --out out/playthrough [--from-step 7]
```

Exit code 1 means a broken door (wrong room or entry, softlock) or an aborted sweep; 3 means the game needs a
restart and `--resume` with the same report continues with the doors not yet run. `--trace` logs every key press and
snapshot. `measure` drives walk, run, turn and quick-turn trials and writes the measured rates to `movement.md`.
`benchmark` turns a report into success rate, frames per door (mean and p95), frames in navigation, cinematics,
menus/messages and door animations, stuck count, path length against the grid path and wall clock.

`route` prints a seed's playthrough steps (door walks, key pickups, key uses) without the game. `playthrough` plays
them from the start room after the seed's start sequence, without warps, and writes `playthrough.{json,md}`. It stops
at the first step that does not pass (exit 1 wrong target or unreachable, 4 stuck, 5 error), writes
`playthrough-dump-NNN.json` and prints the `--from-step` to resume with.

The bot plays at normal game speed: it never uses `SetSpeedMultiplier`. `tools/bot/benchmarks.jsonl` keeps the live
and simulated benchmark history; `SweepBenchmarkTests` fails when the simulated train-room sweep gets slower or less
successful than its last `simulated` line, so append a new line when a change makes it faster.
See [Bot](https://github.com/biorand/re0/wiki/Bot).

## run-beta-agent.ps1

Runs the `biorand-re0 agent` generator against the BioRand beta server. The URL and API key are read from
`~/.biorand/re0-beta.json` (`{ "apiUrl": "https://beta-api.biorand.net", "apiKey": "<key>" }`), so the key never goes on
the command line. See [Workflow](https://github.com/biorand/re0/wiki/Workflow#beta-generator-agent).

```powershell
./tools/run-beta-agent.ps1 -GameDir '<Resident Evil 0 install folder>'   # or set $env:RE0_GAME_DIR
```

The agent offers every item box mode. The files built from Resident Evil HD Remaster (the Box model, the
box list) are embedded in the randomizer (`src/BioRand.RE0/data/itembox/`, biorand/re0#158), so neither the
agent nor `biorand-re0 generate` needs RE1HD. See [Item box data](#item-box-data-158) to rebuild them.

## map

`tools/map/generate-map.cs` generates the room graph `src/BioRand.RE0/data/map.json` from the room/door draft, the
game's Normal item table and hand-curated overrides. See [map/README.md](map/README.md).

## enemies

`tools/enemies/generate-enemies.cs` writes the vanilla enemy records of the Normal table (`arrange\loctbl0100`) to
`src/BioRand.RE0/data/enemies.json`, which the enemy randomizer reads. The game folder is only read.

```sh
dotnet run tools/enemies/generate-enemies.cs -- --game <Resident Evil 0 install folder>
```

`EnemyGameDataTests` checks the file against the game when `RE0_GAME_DIR` is set.

## rooms

`tools/rooms` generates `data/rooms/<scene>.json` and `data/rooms/index.json` (walk grids, floors, walls,
entries, cameras, `.evc2`/`.bes2` zones and triggers, doors, pickups, enemies, and save points), merging
optional manual annotations from `data/rooms/overrides.json`. See [rooms/README.md](rooms/README.md).

```sh
dotnet run --project tools/rooms -- --game <Resident Evil 0 install folder>

# Render offline top-down SVGs + index.html gallery to out/room-viewer/ (no game folder needed)
dotnet run --project tools/rooms -- render
```

## build-loader.sh

The generator embeds the `dinput8.dll` loader from `src/BioRand.RE0/data/dinput8.dll`, which is not in git.
The Dockerfile's `loader` stage builds it with MinGW (Debian's `g++-mingw-w64-i686`) and runs its format tests;
this script runs that stage and copies the DLL out (needs Docker):

```sh
tools/build-loader.sh
```

Without Docker, install MinGW-w64 and CMake (Debian/Ubuntu: `g++-mingw-w64-i686-posix cmake ninja-build`) and
build it directly:

```sh
cmake -S src/loader -B build/loader -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake
cmake --build build/loader
cp build/loader/dinput8.dll src/BioRand.RE0/data/
```

With Wine installed (32-bit, e.g. Debian's `wine32:i386`), `ctest --test-dir build/loader` also runs the tests
under Wine, including `guard_test`. `docker build --target test .` does that too.

On Windows, `src/loader/build.ps1` builds it with MSVC instead; CI builds that path as well (build only). The image
and CI's MinGW build use the same checkout as the generator, so a deployed image always has the loader of its own
commit.

The DLL carries file metadata (Properties > Details) with its git commit as the version (#148). `build-loader.sh`
passes the commit to the Docker build (`--build-arg BIORAND_VERSION=...`); the MSVC and plain CMake builds read it
with `git` at build time.

Without the DLL the solution still builds (with a warning) but generating a mod fails with an error.
The image passes `-p:RequireLoader=true`, so an image build without it fails.

## re0-wine.sh (Linux)

Runs the game on Linux under plain Wine, without the Steam client, with the loader installed. It never writes to
the game folder: the game runs from `<work>/game` (copies of `re0hd.exe` and `steam_api.dll`, `nativePC`
symlinked), in its own Wine prefix. Steam is replaced by the [gbe_fork](https://github.com/Detanup01/gbe_fork)
emulator, which the script downloads (pinned release, checked against a sha256). See
[Linux and Wine](https://github.com/biorand/re0/wiki/Linux-and-Wine) for how it works and what was tested.

```sh
export RE0_GAME_DIR=<Resident Evil 0 install folder>
tools/re0-wine.sh                 # on your desktop, in a 1280x720 Wine virtual desktop
tools/re0-wine.sh --headless      # on a private Xvfb display; prints DISPLAY=:N
import -display :N -window root shot.png    # screenshot (ImageMagick)
tools/re0-wine.sh --kill          # stop the game
tools/re0-wine.sh --headless --seed out/biorand-re0-27003.zip   # install a seed (and its loader), then start
```

Without `--seed`, the loader is `src/BioRand.RE0/data/dinput8.dll` (built with `build-loader.sh` if missing).
An installed seed (`<work>/game/mods`, or `<work>/game/biorand` for seeds made before #109) stays until the next
`--seed` or `--no-seed`. The loader log is `<work>/game/biorand.log`, and debug options go in
`<work>/game/biorand-debug.ini`. `<work>` is `~/.local/share/biorand-re0-wine` unless `RE0_WINE_DIR` is set.
`tools/re0-wine.sh --help` lists the options. The WMV movies need the GStreamer elements from gst-plugins-good,
gst-plugins-ugly and gst-libav: without them the game hangs on its first logo movie. On Arch the script unpacks
just those plugins into `<work>` when they are not installed.

## Generating a seed for in-game tests

```sh
dotnet run --project src/biorand-re0 -- generate -s 27003 -i <game folder> -o out/biorand-re0-27003.zip --test-only-remove-enemies tr06
```

`--test-only-remove-enemies <room>` (hidden, repeatable) takes every enemy record of a room out of the Normal
table so a scripted walk is safe. It is for automated tests only and is not part of the seed configuration.

## Item box data (#158)

The item box's files built from Resident Evil HD Remaster are committed in `src/BioRand.RE0/data/itembox/`, at their
paths in the mod, and embedded in the randomizer. They are the box archive (`nativePC/arc/game/ia/ia7f/ia7f.arc`:
model, materials, textures and lid motions) and the box list (`other_box.gui` and its two textures). Rebuild them
after changing `ItemBoxModel`, `ItemBoxList` or `ItemBoxSheet`:

```powershell
dotnet run tools/itembox-data/build.cs -- --re0 <RE0 folder> --re1hd <Resident Evil HD Remaster folder>
```

RE1HD's `nativePC/arc/room/st01/r100.arc` and `nativePC/arc/id/e_rom/subscr/` `map.arc`, `subscr_eng.arc` and
`subscr.arc`, and RE0's
`nativePC/arc/game/na/na02/na02.arc`, are read. With `RE0_GAME_DIR` and `RE1HD_GAME_DIR` set,
`ItemBoxDataTests.Embedded_MatchesAFreshBuild` fails if the committed files are out of date.

## Item box screen layout (#160)

The item box screen's layout (`Tune` in `src/loader/src/itemboxscreen.cpp`) can be changed while the game runs: with
`biorand-debug.ini`, the loader reads `<game>\biorand-itembox-layout.ini` again whenever it changes. Boot once, then
each change is about 2 seconds:

```powershell
$env:RE0_GAME_DIR = '<game folder>'
./tools/itembox-layout/session.ps1 -Start -Seed <seed zip with an item box>   # box open, cursor in it
./tools/itembox-layout/tweak.ps1 -Name try1 -Layout my-layout.ini -Reference <RE1HD shot>
./tools/itembox-layout/tweak.ps1 -Name try2 -Keys Down, Down                 # scroll, then a shot
./tools/itembox-layout/session.ps1 -Stop                                     # closes the game, restores the save
```

The layout file has `key=v1,v2,...` lines (`sheet=248,128,512,380`, `color_rule=0xFF4D63B0`); keys left out keep
the defaults. Copy the values you settle on into `Tune`. For RE1HD's own screen, `tools/re1hd-helper` (see its
source) opens the item box with RE1HD's inventory key.

## Item box model test mod (#132)

```sh
dotnet run tools/itembox-model/test-mod.cs -- --re0 <RE0 folder> --re1hd <Resident Evil HD Remaster folder> \
    --room 4 --pos 200,0,120 --out out/box-test.zip
```

Makes a mod with the RE1HD item box model (`nativePC/arc/game/ia/ia7f/ia7f.arc`) and one more `locfix00` obstacle
record that places it in a room (room id, room-local position, optional `--yaw` in radians). Put it in the game
folder as `mods\biorand.zip` with the loader and start a new game (for example `boot-new-game.ps1 -Warp tr04:0`).
`--param5` defaults to `00`: the box gets its collision from the game's obstacle table, which only a loader in
`item_box=box` mode extends (`08` turns collision off). Both game folders are only read. Details: [Item Box Model](https://github.com/biorand/re0/wiki/Item-Box-Model).
