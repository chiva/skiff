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

Today, getting a game onto a PSP means downloading it on a computer, plugging in a USB cable,
copying the file to the right folder and unplugging again. Skiff does it from the PSP itself:
pick a game from your RomM library and it lands on the Memory Stick, ready to play.

This guide covers Skiff 0.8.0. Skiff opens on [Home](docs/guide/04-connect-to-romm.md#home-and-the-library).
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

## Features

**Browse**

- [Home](docs/guide/04-connect-to-romm.md#home-and-the-library) with your recently installed games,
  systems, favourites and collections.
- Three library views (Cards, List and Detailed).
- Three [game details layouts](docs/guide/screenshots.md#game-details) (Classic, Showcase and
  Compact) for cover art, facts and descriptions from RomM.
- English and Spanish, following the console's language.

**Download**

- The [queue](docs/guide/04-connect-to-romm.md#download-games) runs while you browse and resumes
  after sleep or a restart. Downloads that RomM converts start over. Skiff retries after a Wi-Fi
  drop. If it gives up, select the failed transfer in **Downloads** to retry.
- **Download all** queues eligible games from Favourites or a collection, up to 64 unfinished
  downloads in total. For PS1 games in folders with a CUE sheet or M3U playlist, open the
  game's details to download it individually.
- Games [sent from RomM's web UI](docs/guide/04-connect-to-romm.md#games-sent-from-romm), from your
  phone or computer, with **Install on device**.

**Play**

- [Start installed PSP and PS1 games](docs/guide/04-connect-to-romm.md#play-installed-games) from
  Skiff on compatible ARK firmware, online or offline.

**Sync saves**

- [PSP saves sync with RomM](docs/guide/06-sync-saves.md) when Skiff starts. Skiff asks when it
  cannot safely choose, and backs up a save on the PSP before replacing it.
- Saves share the RomM slot that clients such as Argosy use for PPSSPP, so a save can move
  [to PPSSPP and back](docs/guide/faq.md#do-my-saves-work-with-ppsspp) (checked with one game).

**Connect securely**

- [Pair](docs/guide/04-connect-to-romm.md#pair-the-psp) by scanning a QR code and approving the PSP
  in RomM. There is no password or token to type.
- [HTTPS, your own certificate authority and client certificates (mTLS)](docs/guide/05-secure-connections.md).

### Supported games

| System | Stored in RomM as | Goes to | Play from Skiff |
|---|---|---|---|
| PSP | ISO, CSO, ZSO, or CHD\* | `ISO/` | Yes |
| [PS1](docs/guide/07-ps1-games.md) | `EBOOT.PBP`, or CHD, CUE with its tracks, or M3U playlist with its discs\* | `PSP/GAME/` | Yes |
| [NES, SNES, Game Boy, Game Boy Color, Game Boy Advance](docs/guide/08-retro-games.md) | ROM file or ZIP | `ROMS/<system>/` | No, open them in your own emulator |

\* RomM converts these as they download, once the server's admin
[turns that on](docs/guide/04-connect-to-romm.md#games-stored-as-chd). Converting PSP games needs
RomM 5.4 or newer. Converting PS1 games needs RomM 5.6, a prerelease for now, and games of several
discs also need [a key file on the server](docs/guide/07-ps1-games.md#multi-disc-server-setup).

Game Boy Advance games play slowly on a PSP-1000. Save sync covers PSP games only, not PS1 or
emulator saves. The [roadmap](docs/development/roadmap.md) has what comes next.

## What you need

- A PSP (any model) already running **ARK** custom firmware (ARK-4 or ARK-5), which Skiff needs to
  connect. It is tested on a PSP-1000 with ARK-5 and firmware 6.61. Installing custom firmware is up
  to you and not covered here.
- For online features, a 2.4 GHz Wi-Fi network that allows 802.11b. With ARK's WPA2 mod
  enabled, the PSP can join WPA2-only networks on compatible routers. Without the mod,
  it needs WPA support. See the [Wi-Fi guide](docs/guide/02-wifi.md).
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
4. Enter your RomM address, choose your Wi-Fi connection, then scan the QR code to pair.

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
