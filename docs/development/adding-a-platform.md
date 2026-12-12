# Adding a platform

> [!NOTE]
> The installer table lives in `src/install/install.c` (`include/skiff/install.h`); PSP and PS1
> are its entries so far. Platform requests are collected with the
> [new platform issue form](https://github.com/chiva/skiff/issues/new?template=new_platform.yml).

Skiff installs a game by downloading it from RomM and putting it where the PSP software that plays
it will look. Supporting a new system means describing that once.

## What a platform needs

| Field | PSP | PS1 | Example (NES, hypothetical) |
|---|---|---|---|
| RomM platform slug | `psp` | `psx` | `nes` |
| Accepted file extensions | `.iso .cso .zso` | `.pbp` | `.nes .zip` |
| Files RomM converts on download (RomM 5.4 `?format=`), and into what | `.chd` → CSO, else ZSO, else ISO | `.chd` → PBP, a `.cue` with its tracks (a ROM of several files, the sheet named by its id) → PBP, and a folder of discs with its `.m3u` (the playlist named by its id) → one multi-disc PBP (needs a RomM whose rom-converto builds PS1 EBOOTs; playlists need rommapp/romm#5966 and `bios/psx/psp.keys`) | none |
| Target folder | `games:` (`ms0:/ISO`) | `ps1games:` (`ms0:/PSP/GAME`) | the emulator's ROM folder, e.g. `ms0:/PSP/GAME/<emulator>/ROMS` |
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
- **One emulator per platform by default**, chosen for compatibility on a PSP-1000; others can be
  offered as a setting.
- **Documented.** Each platform gets a row in the user guide naming the emulator and where to get
  it.
