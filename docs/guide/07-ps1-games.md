# PS1 games

The PSP has its own PlayStation emulator, and custom firmware lets it run any PS1 game packaged as
an `EBOOT.PBP`. Skiff downloads PS1 games from RomM in that form and puts each one where the PSP
looks for it: a folder of its own in `PSP/GAME`, which the XMB lists under **Game → Memory Stick**.

> [!NOTE]
> PS1 games arrive with the release after Skiff 0.7.0. A game stored as an `EBOOT.PBP` works with
> RomM 5.4 or newer. A game stored as a `.chd` or a `.cue` needs a RomM that can convert PS1 discs for the PSP,
> which no RomM release does yet (December 2026). EBOOTs made by RomM's converter have been played
> on a PSP-1000 with ARK custom firmware, and Skiff's own PS1 downloads have been through a test on
> a real PSP with ARK, against a RomM built with that conversion.

## What Skiff can install

RomM must hold your PS1 games in its PlayStation platform: a library folder named `psx` or `ps`.

| How RomM stores the game | What Skiff does |
|---|---|
| One `.pbp` file (an `EBOOT.PBP` you made or already had) | Downloads it as it is |
| One `.chd` file | Asks RomM to convert it into an `EBOOT.PBP` as it downloads, when RomM converts downloads ([Games stored as CHD](04-connect-to-romm.md#games-stored-as-chd) says how the server's admin turns that on) |
| A folder with one `.cue` and its `.bin` tracks | The same: RomM builds the `EBOOT.PBP` from the sheet and its tracks. From the game's details or sent from RomM's web UI; **Download all** leaves these games out |
| Any other folder of several files | Not yet: Skiff lists the game but cannot download it |
| A game of several discs | Not yet: store each disc as its own game, or convert the set to one `EBOOT.PBP` on a computer first |
| `.iso`, `.zip`, `.7z` and others | Never: convert the disc to `.chd` first |

[rom-converto](https://github.com/DevYukine/rom-converto) turns `.cue/.bin` discs into `.chd` or
straight into an `EBOOT.PBP` on a computer, and can put several discs into one `EBOOT.PBP`.

## In the library

When RomM has both PSP and PS1 games, the library's title says which it is listing, **Library
(PSP) >** or **< Library (PS1)**, and the d-pad switches between them: **right** for PS1, **left**
for PSP; the `<` and `>` show which way the other is. Favourites and collections follow the same
switch. Other systems join them the same way ([Retro games](08-retro-games.md#in-the-library)).
When RomM has games of one system only, there is nothing to switch, and the title is just
**Library**.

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

Start the game from the XMB, as any game on the Memory Stick.

- **Music from the disc.** Games that play CD audio tracks need custom firmware that turns them
  back on for homemade EBOOTs, as ARK does. Without it those tracks are silent.
- **Saves** are the PS1 game's memory cards, which the PSP keeps in `PSP/SAVEDATA/<disc ID>`. Skiff
  does not sync them with RomM.
- **Copy protection.** A few European games check for LibCrypt protection, which an `EBOOT.PBP`
  made from a `.chd` or a `.cue` does not carry; such a game may stop working partway.

## When it does not work

| What you see | Why |
|---|---|
| No **(PS1)** in the library's title, and the d-pad does nothing | RomM has no PlayStation platform, or it has no PSP one: check the folder is named `psx` or `ps` and scan it in RomM |
| "PS1 games must be .pbp, .chd or .cue files" | The game is stored another way; see the table above |
| "Its folder must hold one .cue file with its tracks" | The game's folder holds several files without exactly one `.cue`: a game of several discs has one each |
| "This RomM doesn't convert this file for the PSP", or error 221 once the download starts | RomM does not convert downloads, or its converter cannot build PS1 EBOOTs: ask the server's admin, or store the game as an `EBOOT.PBP` |
| Error 223, "The game RomM converted arrived damaged" | What arrived is not a PS1 `EBOOT.PBP`; retry, then check RomM's logs |

More codes are in [Troubleshooting](troubleshooting.md).
