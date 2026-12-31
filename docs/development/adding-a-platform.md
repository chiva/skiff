# Adding a platform

> [!NOTE]
> The installer table lives in `src/install/install.c` (`include/skiff/install.h`): PSP, PS1, and
> the emulated systems NES, SNES, Game Boy, Game Boy Color and Game Boy Advance. The app's own
> table (`APP_PLATFORMS` in `src/app/app_connect.c`) gives each its label, its order on the d-pad
> and its wording. Platform requests are collected with the
> [new platform issue form](https://github.com/chiva/skiff/issues/new?template=new_platform.yml).

Skiff installs a game by downloading it from RomM and putting it where the PSP software that plays
it will look. Supporting a new system means describing that once.

## What a platform needs

| Field | PSP | PS1 | NES (an emulated system) |
|---|---|---|---|
| RomM platform slug | `psp` | `psx` | `nes` |
| Accepted file extensions | `.iso .cso .zso` | `.pbp` | `.nes` |
| Archives unpacked on arrival (`archive_extensions`): the largest file is the game | none | none | `.zip` (RomM's CRC-32 of one is its largest file's, which the unpacked game is checked against) |
| Files RomM converts on download (RomM 5.4 `?format=`), and into what | `.chd` → CSO, else ZSO, else ISO | `.chd` → PBP, a `.cue` with its tracks (a ROM of several files, the sheet named by its id) → PBP, and a folder of discs with its `.m3u` (the playlist named by its id) → one multi-disc PBP (needs a RomM whose rom-converto builds PS1 EBOOTs; playlists need rommapp/romm#5966 and `bios/psx/psp.keys`) | none |
| Target folder | `games:` (`ms0:/ISO`) | `ps1games:` (`ms0:/PSP/GAME`) | `roms:/nes` (`ms0:/ROMS/nes`) |
| A folder per game, and the file's name in it | none: `ISO/Game.iso` | `PSP/GAME/Game/EBOOT.PBP` | none |
| Post-install step | none | none | none |
| Saves location | `ms0:/PSP/SAVEDATA/<game id>*` | `ms0:/PSP/SAVEDATA/<disc id>` (the PSP's PS1 emulator makes it; not synced) | emulator-specific |

The PSP Go stores games on its internal `ef0:` as well as on `ms0:`; installers use logical paths
and the storage layer resolves the device.

## Rules

- **Placement only.** Skiff does not convert, patch or bundle emulators or BIOS files on the PSP.
  RomM may convert a file as it serves it (RomM 5.4's download conversion, with rom-converto), which
  an installer lists in `convert_extensions` and `convert_formats`: that is how a PS1 disc stored
  as CHD becomes the `EBOOT.PBP` the PSP runs. Any conversion on the PSP itself is a separate,
  explicit step with its own design discussion.
- **A game's own folder is Skiff's alone.** An installer with a `folder_file_name` puts each game
  in a folder named after its file. Skiff never writes into a folder that already exists (even an
  empty one) unless it holds its own recorded copy of that game, and never into its own folder.
- **Emulated systems go to `roms:/<RomM slug>`, whatever the emulator.** Skiff does not detect,
  install or launch emulators: the player points the emulator of their choice at the folder once,
  and can change emulators without downloading again. A per-emulator folder layout (RetroArch
  playlists, say) would be an extra step on top of these folders, never a different place.
- **One recommended emulator per system**, chosen for compatibility on a PSP-1000 in a hardware
  run, named in the user guide.
- **Adding a system** is a row in `INSTALLERS`, a row in the app's `APP_PLATFORMS` (label and
  texts: an empty library, an empty collection, and a file of the wrong kind, in every language),
  `APP_PLATFORM_COUNT`, and tests. The `install-table` self-test checks every row's folder resolves
  where Skiff runs.
- **Documented.** Each platform gets a row in the user guide naming its folder and files.
