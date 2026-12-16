# Resident Evil 0: Enhanced

A mod loader and enhancements for Resident Evil 0 HD Remaster (Steam, `re0hd.exe`, MasterRelease Jan 28 2025).
It is a `dinput8.dll` that sits next to `re0hd.exe`: the game loads it at start-up, and it forwards the
DirectInput exports to the system `dinput8.dll`.

* **Mod loader.** Loads every `.zip` and folder in `<game>\mods\`, in name order, without changing the game's
  files. Zips are read in place. A mod mirrors the game folder (`nativePC\...`) and may have a `mod.ini`
  (its name, description and settings such as `start=`, `partner=`, `item_box=`) and a `patches.dat` (memory
  patches for the exe).
* **Enhancements.** An Enhanced page in the game's Options menu (door skip, skip intro video, disable demos;
  kept in the `[ENHANCED]` section of the game's `config.ini`), an item box for mods that ask for one
  (`item_box=` in `mod.ini`), and an in-game debug menu (F5, or Select on a pad).
* **Co-op.** Two-player online co-op (Rebecca on one PC, Billy on the other), started from a Steam invite.
* **Log.** `<game>\enhanced.log`, one file that every run is appended to (never cleared); each run starts with a
  dated `======== <date time>  new run (pid N) ========` line, and every other line with
  `[<local time> <seconds since the run's start> <thread id>]`, as in `[22:48:46.123     6.109 79624] text`. Test
  pairs' harness moves the file aside before each launch.
* **Tests and tools.** `<game>\enhanced-debug.ini` (or the file `RE0_ENHANCED_DEBUG_INI` names) turns on debug
  options, and with `bot=1` the bot channel (`\\.\pipe\re0-enhanced-bot`). It is never read from a mod.

To uninstall, delete `dinput8.dll` and the `mods` folder.

## Building

32-bit only. See `CMakeLists.txt`.

| Way | Command |
|---|---|
| MSVC (Windows) | `build.ps1 [-Destination <path>]`, or `cmake -S . -B build -A Win32` then `cmake --build build --config Release` |
| MinGW | `cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake` then `cmake --build build` |
| Tests only (Linux) | `cmake -S . -B build` then `cmake --build build` and `ctest --test-dir build` |

The version is the git commit it was built from; `-DENHANCED_VERSION=<commit>` sets it when there is no `.git`.

## Authors

IntelOrca, Namsku. MIT licence, see `LICENSE`.

Resident Evil 0 is a trademark of Capcom Co., Ltd. This is a fan project and is not affiliated with Capcom.
