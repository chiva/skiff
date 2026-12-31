# NES, SNES and Game Boy games

The PSP plays older consoles' games through homebrew emulators. Skiff downloads those games from
RomM and puts each system's games in a folder of its own, `ROMS/<system>` on the Memory Stick.
You install the emulator yourself and point it at that folder once; any emulator that can open a
game from a folder works, and you can switch emulators without downloading anything again.

> [!NOTE]
> Skiff does not install emulators, and it never downloads BIOS files. Every system below was
> tested on a PSP-1000 in December 2026 with the emulators the table under
> [Playing](#playing) names.

## What Skiff can install

RomM must hold the games in the platform for their system, a library folder named after the slug
below. Each game must be one file: the game itself, or a `.zip` holding it.

| System | RomM platform (folder) | Files Skiff downloads | Where they go |
|---|---|---|---|
| NES | `nes` | `.nes`, `.zip` | `ROMS/nes` |
| SNES | `snes` | `.sfc`, `.smc`, `.zip` | `ROMS/snes` |
| Game Boy | `gb` | `.gb`, `.zip` | `ROMS/gb` |
| Game Boy Color | `gbc` | `.gbc`, `.zip` | `ROMS/gbc` |
| Game Boy Advance | `gba` | `.gba`, `.zip` | `ROMS/gba` |

A `.zip` is downloaded whole and unpacked on the PSP, so every emulator can open the game. The game
is the largest file in the zip, which must be one of the system's (a readme beside it is fine).
Skiff checks it against the zip's own checksum and, when RomM has one, against RomM's, which RomM
takes from that same file. A zip that is damaged or encrypted, or whose largest file is something
else or over 64 MB, fails with [error 224](troubleshooting.md). Unpacking needs room for the zip and
the game at once for a moment; the zip is gone once the game is in place.

A game stored as a folder of several files, or as `.7z` or any other kind of file, is listed but
cannot be downloaded; its details say why.

## In the library

When RomM has games of more than one system Skiff installs, the library's title names the one it
is listing, such as **< Library (NES) >**, and the d-pad's **left** and **right** step through them
in this order: PSP, PS1, NES, SNES, GB, GBC, GBA. The `<` and `>` show the sides with another
system to go to. Systems RomM does not have are skipped. Favourites, collections and **Download
all** follow the same switch.

Games sent from RomM's web UI ([Install on device](04-connect-to-romm.md#games-sent-from-romm))
work for these systems too, whichever system the library is listing.

## Where the games go

Each game goes into its system's folder under its file's name in RomM:
`ROMS/snes/Super Game (USA).sfc`. A zipped game takes the zip's name with the system's extension:
`Super Game (USA).zip` becomes `ROMS/snes/Super Game (USA).sfc`.

- Skiff never replaces a file it did not install. When the name is taken, Skiff adds the game's
  RomM number: `Super Game (USA) [42].sfc`.
- To remove a game, delete its file on a computer or from your emulator's file browser; Skiff
  notices the next time it starts.

## Playing

Open your emulator from the XMB, browse to `ROMS/<system>` on the Memory Stick, and start the game.
Saves stay where your emulator keeps them; Skiff does not sync them.

These played from `ROMS/` on a PSP-1000; any emulator whose file browser reaches the Memory Stick's
top folder works too.

| System | Emulator |
|---|---|
| NES | RetroArch |
| SNES | RetroArch |
| Game Boy, Game Boy Color | Homer's RIN |
| Game Boy Advance | RetroArch's mGBA core plays them, but slowly on a PSP-1000 |

GBA is the weak one: standalone gpSP, the fast GBA emulator, cannot browse outside `PSP/`, so it
cannot open `ROMS/gba`, and RetroArch's gpSP core crashed the PSP in December 2026's test. Copy a
game from `ROMS/gba` into gpSP's own folder on a computer to play it there.
