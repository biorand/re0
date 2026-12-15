<h1 align="center">BioRand 0</h1>
<p align="center">A randomizer for Resident Evil 0 HD Remaster.</p>

<p align="center">
  <a href="#prerequisites">Prerequisites</a> ·
  <a href="#install"><b>Install</b></a> ·
  <a href="https://biorand.net">BioRand</a> ·
  <a href="https://github.com/biorand/re0/wiki">Wiki</a> ·
  <a href="https://github.com/biorand/re0/issues">Issues</a> ·
  <a href="#license">License</a>
</p>

<p align="center">
  <a href="https://biorand.net"><img src="https://img.shields.io/badge/website-biorand.net-0ab887" alt="BioRand website"></a>
  <a href="https://github.com/biorand/re0/actions/workflows/ci.yml"><img src="https://github.com/biorand/re0/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="https://discord.gg/8WAr38Svxd"><img src="https://img.shields.io/badge/Discord-BioRand-5865F2?logo=discord&logoColor=white" alt="BioRand Discord"></a>
</p>

Randomizes key items, pickups, and enemies in Resident Evil 0 (Normal difficulty only). Key placement checks Billy and Rebecca's split points so seeds stay beatable. Installing a seed adds `dinput8.dll` and `mods\biorand.zip` to your game folder without modifying your original game files. `dinput8.dll` is [Resident Evil 0: Enhanced](src/loader/README.md), the mod loader that runs the seed.

Part of [BioRand](https://biorand.net).

## Prerequisites

| Requirement | Details |
| --- | --- |
| **Game** | [Resident Evil 0](https://store.steampowered.com/app/339340/Resident_Evil_0/) on Steam (Jan 28, 2025 PC build) |
| **Windows** | Windows 10 or 11 |
| **Linux / Steam Deck** | Untested (Wine / Proton likely needs `WINEDLLOVERRIDES="dinput8=n,b" %command%`) |
| **Building from source** | [.NET 10 SDK](https://dotnet.microsoft.com/download/dotnet/10.0) (optional) |

## Install

1. Extract the seed zip into your Resident Evil 0 folder, next to `re0hd.exe`, and overwrite the existing files.
   This puts `dinput8.dll` (Resident Evil 0: Enhanced) next to `re0hd.exe` and the seed in `mods\biorand.zip`. A new seed replaces the old one.
2. Start the game on Normal difficulty.

To uninstall, delete `dinput8.dll` and the `mods` folder.

Resident Evil 0: Enhanced loads every `.zip` and folder in `mods`, in name order; see the
[Loader](https://github.com/biorand/re0/wiki/Loader#mods) wiki page.

## License

[MIT License](LICENSE). Resident Evil 0: Enhanced (`src/loader`) has its own [LICENSE](src/loader/LICENSE).

<sub>Resident Evil 0 is a trademark of Capcom Co., Ltd. This is a fan project and is not affiliated with Capcom.</sub>
