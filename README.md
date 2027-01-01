<h1 align="center">
  <img src="assets/brand/skiff-icon0.svg" alt="Skiff" width="288">
</h1>

<p align="center">
  <strong>Your <a href="https://github.com/rommapp/romm">RomM</a> library, on your PSP. Browse, download, play.</strong>
</p>

<p align="center">
  <a href="https://github.com/chiva/skiff/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/chiva/skiff/actions/workflows/ci.yml/badge.svg"></a>
  <a href="https://github.com/chiva/skiff/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/chiva/skiff?include_prereleases"></a>
  <a href="LICENSE"><img alt="MIT License" src="https://img.shields.io/github/license/chiva/skiff"></a>
</p>

> [!WARNING]
> **Early development.** Skiff browses and downloads your RomM library on a real PSP, but expect
> rough edges, and copy `PSP/SAVEDATA/` to your computer before you try save sync. Follow the
> [roadmap](docs/development/roadmap.md) or watch releases.

Today, getting a game onto a PSP means downloading it on a computer, plugging in a USB cable,
copying the file to the right folder and unplugging again. Skiff does it from the PSP itself:
pick a game from your RomM library and it lands on the Memory Stick, ready to play.

The development build opens on [Home](docs/guide/04-connect-to-romm.md#home-and-the-library).
Press **START** for Systems, **SELECT** for the menu and **Square** for Downloads.
In a library, press **Triangle**, then confirm **View** to switch between Cards, List and Detailed.

| Home · Recently installed | Systems |
| --- | --- |
| ![Home showing recent games and a preview of the Systems shelf](docs/development/home/home.png) | ![System cards with NES selected](docs/development/home/systems.png) |
| **Detailed view** | **Downloads** |
| ![Selected cover beside a mixed-platform list](docs/development/home/detailed.png) | ![Transfer progress, waiting games and a failed download](docs/development/home/downloads.png) |

[Take the screenshot tour](docs/guide/screenshots.md) to see pairing, all three library views,
[the three game details layouts](docs/guide/screenshots.md#choose-a-game-details-layout), saves and settings.
These PPSSPP captures use synthetic games.

Skiff is an independent project. It is not made by or affiliated with the RomM team or Sony.

## What it will do

| | Now | Later |
|---|---|---|
| Browse your RomM PSP library with installed / not installed status | ✅ | |
| Download PSP games (ISO, CSO, ZSO) to `ms0:/ISO/`, resuming broken downloads | ✅ | |
| Pair with RomM by approving a code in the web UI (no typing tokens) | ✅ | |
| HTTPS, your own certificate authority, and client certificates (mTLS) | ✅ | |
| Cover art beside each game's details, kept on the Memory Stick (0.3.0) | ✅ | |
| A game's facts and description from RomM beside its cover, the description scrolling (0.6.0) | ✅ | |
| Favourites and collections from RomM, and "download all" for either (0.4.0) | ✅ | |
| Sync PSP saves with RomM: one-sided changes sync on their own, and Skiff asks only when it cannot safely choose (0.4.0) | ✅ | |
| Get games sent from RomM's web UI (Install on device, RomM 5.4) (0.5.0) | ✅ | |
| PSP games stored as CHD, converted to CSO by RomM 5.4 as they download (0.7.0) | ✅ | |
| PS1 games into `PSP/GAME`, stored as `EBOOT.PBP`, or as CHD or `.cue` with its tracks that RomM converts (after 0.7.0; converting needs a RomM that converts PS1 discs) | ✅ | |
| [Play installed PSP and PS1 games](docs/guide/04-connect-to-romm.md#play-installed-games) directly on compatible ARK firmware, including offline | ✅ | |
| PS1 games of several discs, from a folder with their `.m3u` playlist, as one `EBOOT.PBP` (after 0.7.0; needs a RomM that converts playlists, and its `psp.keys`) | ✅ | |
| NES, SNES, Game Boy, Game Boy Color and GBA games into `ROMS/<system>`, for the PSP emulator of your choice ([tested on a PSP-1000](docs/development/hardware-findings.md#emulated-systems-r1); GBA games play slowly there) | ✅ | |
| More retro systems, and RetroArch playlists | | ✅ |

Saves go to the same RomM slot where RomM clients such as Argosy keep PPSSPP's saves, and a real
PSP and PPSSPP 1.20.4 load each other's saves (checked with one game). RomM's in-browser player
uploads no PSP saves (a game's own save data) to RomM.
See [Sync saves](docs/guide/06-sync-saves.md).

## What you need

- A PSP (any model) already running **custom firmware**. Skiff is tested on ARK-5 with firmware
  6.61; installing custom firmware is up to you and not covered here.
- For online features, a Wi-Fi network the PSP can join. The PSP is old: it needs 2.4 GHz, 802.11b and WPA (not
  WPA2-only or WPA3). The [Wi-Fi guide](docs/guide/02-wifi.md) shows how to set up a safe one.
- A [RomM](https://github.com/rommapp/romm) server, version 5.3 or newer (5.4 or newer to sync
  saves and to get games sent from its web UI). Skiff has been tested through the **5.6** line
  with **5.6.0-alpha.1**. See [PS1 conversion and multi-disc setup](docs/guide/07-ps1-games.md#multi-disc-server-setup).
- Games you own. Skiff does not provide games.

New to all this? Start with the **[step-by-step guide](docs/guide/README.md)**. It assumes no
technical background.

## Quick start (for people who have done this before)

1. Download `skiff-<version>.zip` from [Releases](https://github.com/chiva/skiff/releases/latest).
2. Unzip it at the root of the Memory Stick. You should get `PSP/GAME/Skiff/EBOOT.PBP`.
3. On the PSP: Game → Memory Stick → Skiff.

## Documentation

- [User guide](docs/guide/README.md): firmware, Wi-Fi, installing, connecting to RomM, secure
  connections, syncing saves, troubleshooting, FAQ.
- [Screenshot regeneration and hardware checks](docs/development/home.md#reproduce)
- [Developer docs](docs/development/README.md): architecture, toolchain, debugging over USB,
  testing, adding a platform, roadmap.

## Contributing

Bug reports, platform requests and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).
Security problems: see [SECURITY.md](SECURITY.md).

## Credits

- [RomM](https://github.com/rommapp/romm), the library server Skiff talks to.
- [pspdev](https://github.com/pspdev), the open-source PSP toolchain.
- [Grout](https://github.com/rommapp/grout) and [RomM Vita](https://github.com/abduznik/rommvita),
  RomM clients for other handhelds that showed the way.
- [pkgi-psp](https://github.com/bucanero/pkgi-psp), which proved HTTPS downloads work on a PSP.

## License

[MIT](LICENSE). "PSP" and "PlayStation" are trademarks of Sony Interactive Entertainment.
