# PS1 games

The PSP has its own PlayStation emulator, and custom firmware lets it run any PS1 game packaged as
an `EBOOT.PBP`. Skiff downloads PS1 games from RomM in that form and puts each one where the PSP
looks for it: a folder of its own in `PSP/GAME`, which the XMB lists under **Game → Memory Stick**.

> [!NOTE]
> PS1 games arrive with the release after Skiff 0.7.0. A game stored as an `EBOOT.PBP` works with
> RomM 5.4 or newer. [RomM 5.6.0-alpha.1](https://github.com/rommapp/romm/releases/tag/5.6.0-alpha.1)
> is a prerelease that can convert CHD discs, CUE sheets with tracks and M3U playlists
> into PSP EBOOTs. Enable download conversion on the server. Multi-disc games also
> require [server configuration](#multi-disc-server-setup).

## What Skiff can install

RomM must hold your PS1 games in its PlayStation platform: a library folder named `psx` or `ps`.

| How RomM stores the game | What Skiff does |
|---|---|
| One `.pbp` file (an `EBOOT.PBP` you made or already had) | Downloads it as it is |
| One `.chd` file | Asks RomM to convert it into an `EBOOT.PBP` as it downloads, when RomM converts downloads ([Games stored as CHD](04-connect-to-romm.md#games-stored-as-chd) says how the server's admin turns that on) |
| A folder with one `.cue` and its `.bin` tracks | The same: RomM builds the `EBOOT.PBP` from the sheet and its tracks. From the game's details or sent from RomM's web UI; **Download all** leaves these games out |
| A folder with a game's discs (`.chd`, or `.cue` with tracks) and one `.m3u` playlist of them | RomM builds one `EBOOT.PBP` that holds every disc, up to five, from the playlist (see [Games of several discs](#games-of-several-discs)). From the game's details or sent from RomM's web UI; **Download all** leaves these games out |
| An `.m3u` playlist at the top of the platform's folder, its discs beside it | Not as it is: move the playlist and its discs into a folder of their own |
| Any other folder of several files | Not yet: Skiff lists the game but cannot download it |
| `.iso`, `.zip`, `.7z` and others | Never: convert the disc to `.chd` first |

[rom-converto](https://github.com/DevYukine/rom-converto) turns `.cue/.bin` discs into `.chd` or
straight into an `EBOOT.PBP` on a computer, and can put several discs into one `EBOOT.PBP`.

### Games of several discs

A game of several discs downloads as one `EBOOT.PBP`, and the PSP switches discs from the HOME
menu (**Switch Discs**) when the game asks for the next one. For RomM to build it:

- The discs and their `.m3u` playlist must share a folder of their own in RomM's `psx` folder,
  such as `psx/Final Fantasy VII (USA)/`. RomM refuses to convert a playlist that sits at the top
  of `psx` among other games.
- The server needs the [multi-disc table](#multi-disc-server-setup) to build one EBOOT
  with a working **Switch Discs** menu.
- One `EBOOT.PBP` holds at most five discs, and no more than 4 GB, the largest file the PSP stores.

For one disc with both a `.cue` and a playlist, Skiff asks for the `.cue`, which RomM
converts without a key file. If another disc is a `.chd`, Skiff requires one playlist
so the download includes both discs.

### Multi-disc server setup

The official RomM **5.6.0-alpha.1** image includes rom-converto **0.29.0** without
the multi-disc table. RomM requests a single PBP for the whole playlist. Without
the table, that request fails with HTTP 406 and Skiff shows **error 221**, even
when single-disc conversions work. A ready-made multi-disc EBOOT skips conversion
and needs no key file on the server.

1. [Enable download conversion](04-connect-to-romm.md#games-stored-as-chd) in RomM.
2. Create or edit `bios/psx/psp.keys` under the RomM library. With the default Docker
   mount, the path inside the container is `/romm/library/bios/psx/psp.keys`.
   Give the RomM process read access. Keep the file on the server and out of shared logs.
3. Use a plain text file with one `name = hex` entry per line. Only this entry is
   needed for multi-disc PS1 conversion. Replace the entire placeholder, including
   the brackets, with **128 consecutive hexadecimal digits** (64 bytes). Use no
   quotes, spaces within the value or `0x` prefix. It must be the real table:
   rom-converto checks the value and skips any other, even one of the right length.

   ```text
   psp_pops_multidisc_table = <128 hexadecimal digits>
   ```

   For a starting point, see [rom-converto's key file guide](https://github.com/DevYukine/rom-converto/blob/v0.29.0/docs/keys.md)
   and search the upstream project for the entry name in its PS1 PBP code.
4. Retry the playlist from game details. If error 221 persists, check the path
   from inside the container, file permissions, the entry's value and the playlist's
   relative paths. Each disc must be in the game's own folder.
5. If RomM's log says `Running rom-converto from a temp folder instead of` the `bios/psx`
   folder, a file named `.env` sits in that folder, in `bios` or at the top of the library.
   RomM then never reads `psp.keys`. Check what uses that `.env` before you move it out of
   the library.

## In the library

Open **Systems → PS1** on Home. Favourites and collections can include PS1 games alongside other systems. Press **Triangle** in the expanded browser to filter by system.

A PS1 game's details and download work as a PSP game's do. The details of a game Skiff cannot
install say why. A game stored as one file is also greyed out in the list; a game stored as a
folder is not, because Skiff learns what the folder holds only when it opens the details. A `.chd`
or a `.cue` shows **Downloads as PBP: RomM converts it first**; RomM needs a moment before the
download starts, and Skiff says so while it waits.

Games sent from RomM's web UI ([Install on device](04-connect-to-romm.md#games-sent-from-romm))
work for PS1 games too, whichever platform the library is listing.

## Where the game goes

Each game gets a folder named after its file in RomM, holding the game as `EBOOT.PBP`:
`PSP/GAME/Crash Bandicoot (USA)/EBOOT.PBP`.

- Skiff never puts a game into a folder that is already there, even an empty one, unless it holds
  the copy Skiff itself installed of that same game. When the name is taken, Skiff adds the game's
  RomM number: `Crash Bandicoot (USA) [42]`.
- A cancelled download removes the folder it made, unless something else is in it by then.
- To remove a game, delete it from the XMB or delete its folder on a computer; Skiff notices the
  next time it starts.

## Playing

Choose **Play** from [game details or the Installed browser](04-connect-to-romm.md#play-installed-games)
on compatible ARK firmware. Skiff starts the PSP's built-in POPS emulator with the local
`EBOOT.PBP`. You can also start the game from **Game → Memory Stick** in the XMB.

- **Music from the disc.** Games that play CD audio tracks need custom firmware that turns them
  back on for homemade EBOOTs, as ARK does. Without it those tracks are silent.
- **Saves** are the PS1 game's memory cards, which the PSP keeps in `PSP/SAVEDATA/<disc ID>`; a
  game of several discs keeps one folder, named after its first disc. Skiff does not sync them
  with RomM.
- **Copy protection.** A few European games check for LibCrypt protection, which an `EBOOT.PBP`
  made from a `.chd` or a `.cue` does not carry; such a game may stop working partway.

## When it does not work

| What you see | Why |
|---|---|
| No **PS1** card in Systems | RomM has no PlayStation platform. Check the folder is named `psx` or `ps` and scan it in RomM |
| "PS1 games must be .pbp, .chd or .cue files" | The game is stored another way; see the table above |
| "Its folder must hold one .cue file with its tracks, or one .m3u playlist with its discs" | The game's folder holds several files without exactly one `.cue` or, for a game of several discs, exactly one `.m3u`. One `.cue` beside another disc's `.chd` needs a playlist too: add an `.m3u` that lists both discs, then scan the platform in RomM |
| "RomM converts one only from a folder with its discs" | The `.m3u` sits at the top of RomM's `psx` folder: move it and its discs into a folder of their own, then scan the platform in RomM |
| "This RomM doesn't convert this file for the PSP", or error 221 once the download starts | RomM does not convert downloads, or its converter cannot build PS1 EBOOTs: ask the server's admin, or store the game as an `EBOOT.PBP`. For a game of several discs, also check [the server setup](#multi-disc-server-setup) |
| Error 223, "The game RomM converted arrived damaged" | What arrived is not a PS1 `EBOOT.PBP`; retry, then check RomM's logs |

More codes are in [Troubleshooting](troubleshooting.md).
