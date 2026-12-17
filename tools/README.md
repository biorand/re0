# tools

In-game test harness for agents (Windows, PowerShell 7). See the wiki page
[Workflow](https://github.com/biorand/re0/wiki/Workflow#in-game-test-harness) for details.

```powershell
$env:RE0_GAME_DIR = '<Resident Evil 0 install folder>'
$env:RE0_SHOT_DIR = '<where screenshots go>'

# Boot to a new game on Normal and capture the first room, then close the game.
./tools/boot-new-game.ps1 -Walk -Close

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

## Warping to a room

With the loader (`dinput8.dll`) in the game folder, `-Warp <room>:<entry>` starts a new game and then jumps to
that room the way a door does, so a test can start anywhere. It writes `<game>\enhanced-debug.ini`, waits for the
loader's `room=<room>` log line, saves `warp-<room>.png` and deletes `enhanced-debug.ini` again.

```powershell
./tools/boot-new-game.ps1 -Warp tr05:0 -Close

# More options: F9 cycles through -WarpList, -Give puts one-slot items in Rebecca's bag.
Set-Re0Debug -WarpList 'tr02:0', 'tr05:0' -Give '43:1'   # then Start-Re0 / boot-new-game.ps1 -Warp ...
Clear-Re0Debug
```

`enhanced-debug.ini` is for tests only: the loader reads it only from the game folder, never from a mod, and the
mod builder refuses to put it in a seed zip. See
[Loader](https://github.com/biorand/re0/wiki/Loader#debug-options-enhanced-debugini). A loader built before #186
uses the old BioRand names for its debug options file and log, so these tools can't drive it.

## Debug menu

F5 always opens the loader's debug menu over the game, with or without `enhanced-debug.ini`: room jump, save anywhere,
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
that never become playable are reported with a screenshot, and the game is restarted for the remaining rooms.
Afterwards the seed is uninstalled again. See
[Workflow](https://github.com/biorand/re0/wiki/Workflow#verifying-a-seed-in-game-toolsverify-seedps1).

Checks per record, addressed as `<room>/<index in the room's block of arrange\loctbl0100>`:

* item location: the record holds the spoiler's item and amount, and its pickup unit gives them. An empty location
  must be type 0 with no unit.
* enemy edit: the record holds the new type, state and param. A record without a spawn flag must have a live unit;
  with a flag, the unit can be missing because warps skip the story.
* added enemy (`enemyCount.added`): the appended record holds the spoiler's type, state and param, has no spawn
  flag and has a live unit.
* removed enemy (`enemyCount.removed`): the record is type 0 and has no unit.

The game folder must not have a mod installed (no `dinput8.dll` or `mods` folder); the script restores it to
vanilla afterwards, also on errors.

```powershell
dotnet run --project src/biorand-re0 -- generate --seed 1234 -i $env:RE0_GAME_DIR -o out/biorand-re0-1234.zip --spoiler-json
./tools/verify-seed.ps1 -Seed out/biorand-re0-1234.zip            # report in out/verify-biorand-re0-1234/

# A seed from beta has no spoiler JSON: the script regenerates it from the zip's seed and config and checks
# that the regenerated loctbl.arc is identical. Its loader may predate the spawn log, so pass a local build.
./src/loader/build.ps1
./tools/verify-seed.ps1 -Seed biorand-re0-1234.zip -Loader artifacts/loader/Release/dinput8.dll
```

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

`tools/enemies/generate-spawns.cs` writes `src/BioRand.RE0/data/enemy-spawns.json`: per room, the number of records
in the room's `loctbl0100` and `locfix00` blocks and up to 24 floor points where the enemy count option
(`enemies/count/*`, #102) may add enemies. Save, safe and item box rooms never get enemies, so they have no entry. It reads `data/rooms/<room>.json` and the scene archives. A point is the
center of a walk-grid cell on the room's main floor level (within 50 cm of height 0, no stairs) with at least 60 cm
of `<room>a.sbc` clearance in the room and each of its variant scenes, at least 250 cm from every entry point,
150 cm from save points and item boxes, 100 cm from vanilla enemies, 75 cm from pickups and objects, outside door
and entry trigger zones (plus 100 cm) and event trigger zones (plus 50 cm), and 100 cm from the other points.
Each point also needs walkable floor within 10 cm of its height in every variant scene.

```sh
dotnet run tools/enemies/generate-spawns.cs -- --game <Resident Evil 0 install folder>
```

`EnemyCountGameDataTests` checks the record counts against the game when `RE0_GAME_DIR` is set.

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
passes the commit to the Docker build (`--build-arg ENHANCED_VERSION=...`); the MSVC and plain CMake builds read it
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
An installed seed (`<work>/game/mods`) stays until the next `--seed` or `--no-seed`. The loader log is
`<work>/game/enhanced.log`, and debug options go in `<work>/game/enhanced-debug.ini`. `<work>` is
`~/.local/share/biorand-re0-wine` unless `RE0_WINE_DIR` is set.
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

The item box screen's layout (`Tune` in `src/loader/src/enhanced/itemboxscreen.cpp`) can be changed while the game runs: with
`enhanced-debug.ini`, the loader reads `<game>\enhanced-itembox-layout.ini` again whenever it changes. Boot once, then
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

## enhanced-label

`tools/enhanced-label/make_label.py` builds the "Enhanced" label of the Options menu (biorand/re0#138) from glyphs of
the game's own option labels and writes `src/loader/src/enhanced/enhanced_label.h`, which the loader draws into the option
textures (`optionstex.cpp`). Needs numpy and Pillow; the game folder is only read.

```sh
python tools/enhanced-label/make_label.py <Resident Evil 0 install folder> src/loader/src/enhanced/enhanced_label.h
```

## symbols

`tools/symbols/re0hd.symbols.txt` names about 16,650 functions and 4,500 data addresses of the Jan 28 2025
`re0hd.exe`, matched from the Switch build's symbol table, with hand-checked names in `re0hd.overrides.txt`.
`export.py` writes it out as an IDA map, x32dbg labels or a list for the Ghidra script in `symbols/ghidra/`.
`match.py` makes the list again from your own Switch `main` and unpacked `re0hd.exe`. See
[symbols/README.md](symbols/README.md).

```sh
python tools/symbols/export.py tools/symbols/re0hd.symbols.txt <out dir>
```
