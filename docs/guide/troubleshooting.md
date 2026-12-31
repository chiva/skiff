# Troubleshooting

Skiff shows every error as a sentence plus a number in brackets, e.g.
"Could not reach the RomM server [102]". Find the number below. Include it in bug reports.

## Skiff does not appear in the Game menu

- The folder layout must be exactly `PSP/GAME/Skiff/EBOOT.PBP` at the top of the Memory Stick. A
  common mistake is an extra folder level, like `PSP/GAME/skiff-0.1.0/PSP/GAME/Skiff/`.
- Custom firmware must be running. Check System Information mentions ARK.

## Skiff starts, then the PSP returns to the menu or freezes

Turn the PSP fully off (hold the power switch up for 3 seconds) and try again. If it keeps
happening, [open a bug report](https://github.com/chiva/skiff/issues/new?template=bug_report.yml)
with your PSP model and firmware.

## The PSP is not listed in Install on device

RomM's web UI lists a device under **Install on device** only once the device has told RomM it can
receive games. For the PSP ("Skiff on PSP") to be listed:

- RomM must be **5.4 or newer**, with Install on device turned on (it is unless the server's
  administrator set `DEVICE_INSTALL_ENABLED=false`). Skiff's **Settings → Games from RomM** row says
  **Needs RomM 5.4** or **Turned off in RomM** otherwise.
- The PSP must be **paired with the device permissions** ticked, and you must be signed in to the
  web UI as the RomM user that approved the pairing: RomM lists only your own devices. A PSP paired
  without them (by a Skiff older than 0.4.0, with them unticked, or with a token pasted by hand)
  says **Pair again to allow it** in that row: choose it and pair again.
- **Skiff must have connected once since** you updated it to 0.5.0, paired it or turned the row on:
  it tells RomM each time it connects. Open Skiff and wait for the library.
- The **Games from RomM** row must say **On**.

The PSP shows as online only while Skiff is open and connected. If you deleted the PSP's device in
RomM, pair again. A game sent anyway waits in RomM until Skiff picks it up, for up to 2 days.

## The PSP stays listed after changing user or server

After you change the server in Skiff, or pair again as another RomM user, the PSP's old device
("Skiff on PSP", on the old server or under the old RomM user) still says it can receive games, so
RomM keeps listing it (offline), and games sent to it expire unseen after 2 days. Skiff no longer
uses that device and cannot change it: sign in to that RomM as that user and delete the device
under **Settings → Devices**.

## Not an error (5)

| Code | Meaning | What to try |
|---|---|---|
| 5 | Cancelled | Nothing to fix: the download was cancelled from the queue, and its partial file deleted. Choose the game again to download it from the start |

## Network errors (100–111)

| Code | Meaning | What to try |
|---|---|---|
| 100 | Wi-Fi off or no network profile | Flip the Wi-Fi switch on; set up a connection in Network Settings ([guide](02-wifi.md)) |
| 101 | The server name could not be found | Check the address in Settings; try the server's IP address instead of its name |
| 102 | The server did not answer | Is RomM running? Can the PSP's network reach it? Open the same address on a phone on the same Wi-Fi |
| 103 | The server took too long | Weak Wi-Fi signal; move closer to the router |
| 104 | Secure connection failed | The server may require TLS settings the PSP cannot do (TLS 1.3 only). Allow TLS 1.2 on the proxy |
| 105 | Server certificate not trusted | Self-signed or private CA: set `ca_file` ([guide](05-secure-connections.md#https-with-your-own-certificate-authority)) |
| 106 | Client certificate rejected | Check `cert_file`/`key_file` names, that the certificate is signed by the CA the proxy trusts, and that it has not expired |
| 107 | Not enough randomness for a secure connection | The PSP's hardware random number generator failed a check. Restart Skiff; if it happens again, report a bug with your PSP model and custom firmware version |
| 108 | The PSP's date and time are wrong | Certificates are only valid between two dates, so the PSP needs the right date to check them. Set it in Settings → System Settings → Date & Time Settings. The date often resets after the battery runs completely flat |
| 109 | Networking needs ARK custom firmware | Every connection, even plain HTTP, needs random numbers from the PSP's hardware generator, which Skiff reads through ARK-4 or ARK-5. Other custom firmware runs Skiff but cannot connect. Install ARK following its own instructions (for ARK-5, [FasterARK](https://github.com/PSP-Arkfive/FasterARK)) |
| 110 | Could not join the Wi-Fi network | The PSP has the connection saved but could not join it. Check that the access point is on and in range, and that its settings suit the PSP: 2.4 GHz, 802.11b allowed, WPA/WPA2 mixed rather than WPA2-only ([guide](02-wifi.md)). Test the connection in Settings → Network Settings |
| 111 | The connection to the server was lost | The connection dropped in the middle of a transfer, usually because the Wi-Fi signal faded, the PSP's Wi-Fi switch was turned off or the server restarted. Move closer to the router and try again; a download continues from where it stopped |

## RomM errors (200–224)

| Code | Meaning | What to try |
|---|---|---|
| 200 | Login rejected | The token was deleted or expired: in **Settings**, choose **Pair again** |
| 201 | Not allowed | Your RomM user lacks permission; check its role in RomM |
| 202 | Not found | The game was removed from RomM. Quit and open Skiff again to see the current list |
| 203 | Server error | Check RomM's logs |
| 204 | Unexpected response | Often a proxy login page (e.g. Authelia, Cloudflare Access) in front of RomM. Exempt `/api/` for devices, or use mTLS |
| 205 | Unsupported RomM version | Update RomM to 5.3 or newer |
| 206 | The file does not match RomM's checksum | The whole file arrived, but its CRC32 is not the one RomM recorded, so Skiff deleted it rather than install a damaged game. This usually means the file was replaced on the server after RomM scanned it: rescan the platform in RomM, then download again. If it keeps happening with the same file, the copy on the server may be damaged |
| 207 | Pairing was refused in RomM | Someone chose to deny this PSP on RomM's pairing page. If that was a mistake, start pairing again on the PSP and approve it |
| 208 | The pairing code expired | The code is valid for a few minutes (the PSP counts them down) and only once. On the PSP choose **New code**, then scan the new QR code or open the new address in time |
| 209 | Pairing was approved without the permissions Skiff needs | On RomM's pairing page, someone unticked reading platforms or ROMs, so the token could neither browse nor download; Skiff did not keep it. Delete the half-approved device in RomM, pair again and leave those two permissions ticked (the others, for save sync and collections, may be unticked) |
| 210 | A cover in a format Skiff cannot show | Only in `skiff.log`: the game shows without its cover. Skiff shows PNG covers, which RomM makes for every cover it downloads; artwork uploaded in RomM's web UI as JPEG, WebP, GIF or AVIF keeps its format. Upload a PNG instead |
| 211 | A cover Skiff could not read | Only in `skiff.log`: the game shows without its cover. The picture is damaged, or larger than 1024 pixels on a side (RomM's small covers are a few hundred). Choose another cover for the game in RomM |
| 212 | RomM has a newer save | Another device (a second PSP, or PPSSPP through a client such as Argosy) saved this game in RomM after this PSP last synced it, so RomM kept that save rather than replace it with this PSP's. Nothing was overwritten: Skiff compares the two again by itself, and Settings → **Saves** asks which to keep ([Sync saves](06-sync-saves.md#which-save-when-skiff-asks)) |
| 213 | The save is too large for RomM | RomM, or a proxy in front of it, refused the upload as too large. RomM accepts saves of up to 512 MB unless `MAX_ASSET_UPLOAD_SIZE_BYTES` sets another limit; a reverse proxy may allow far less (nginx: `client_max_body_size`, 1 MB by default). Raise the proxy's limit for `/api/saves` |
| 214 | Too many collections, or too large ones | RomM sends every collection you can see (yours and other users' public ones) in one answer, with every game in it, and that answer is too large for the PSP's memory: about 3,300 games with covers across all of them, or more than 128 collections. Browsing and favourites are not affected. Make large collections of your own smaller (or delete those you no longer use), or ask whoever owns a large public one to make it private; then choose **Retry** |
| 215 | Save sync needs RomM 5.4 or newer | Browsing and downloading work with RomM 5.3, but syncing saves relies on what RomM 5.4 added: a record of what each device synced, and the save ID it reads from each PSP game when it scans. Update RomM to 5.4 or newer, then rescan the PSP platform so RomM reads each game's save ID |
| 216 | This PSP may not sync saves | RomM refused a save sync request with this PSP's token: your RomM user's role lacks the save permissions (reading and writing assets and devices), or the token no longer has them. In **Settings**, choose **Pair again** and leave save sync ticked; your downloads and installed games stay. If it keeps happening, check that your RomM user's role may read and write assets and devices. A PSP paired by an older Skiff, with save sync unticked on RomM's pairing page, or with a token pasted by hand shows no error: Settings → **Saves** offers **Pair again** ([Sync saves](06-sync-saves.md)) |
| 217 | The save from RomM does not match its checksum | The save arrived whole, but its contents are not the ones RomM recorded for it, so Skiff did not restore it: the save on this PSP is untouched. This usually means the save file was changed on the server; sync again. If it keeps happening, upload the save again from the device that made it |
| 218 | RomM did not let this PSP receive games | Only in `skiff.log`: RomM refused this PSP's token when Skiff told RomM it can receive games sent from RomM's web UI (**Install on device**), asked for them or reported one. The token lacks the device permissions (writing devices, reading ROMs), or it is not this PSP's own (a token pasted by hand). When RomM refuses Skiff's registration or its request for games, Skiff stops asking, and **Settings → Games from RomM** says **Pair again to allow it**: choose it and leave the device permissions ticked; your downloads and installed games stay. If it keeps happening, check that your RomM user's role may write devices ([Games sent from RomM](04-connect-to-romm.md#games-sent-from-romm)) |
| 219 | Skiff can't install games of that platform | Not shown on the PSP: it is the reason RomM shows ("Skiff can't install games of that platform [219]", or "Skiff no puede instalar juegos de esa plataforma [219]" on a PSP set to Spanish) for a game sent to this PSP from RomM's web UI that belongs to a platform Skiff does not install. RomM offers **Install on device** for games of any platform but Windows ones, but Skiff only installs PSP, PS1, NES, SNES, Game Boy, Game Boy Color and Game Boy Advance games ([NES, SNES and Game Boy games](08-retro-games.md)). Send a game from one of those platforms instead |
| 220 | RomM is still converting the game | Not an error: RomM is converting a game stored in a format the PSP cannot run (such as CHD) into one it can, and asked Skiff to come back later. Skiff waits and asks again by itself; a whole UMD takes RomM a few minutes |
| 221 | RomM cannot convert this game for the PSP | The game is stored in a format the PSP cannot run (such as CHD), and RomM would not convert it into one it can. Download conversion is off on the server (an admin turns it on with `ROM_CONVERTO_ENABLED` and, in RomM's settings, conversion of downloads), or RomM tried and failed, or its conversion cache is full. For a PS1 playlist, check the [multi-disc server setup](07-ps1-games.md#multi-disc-server-setup). Ask the RomM admin, or store a PSP game as ISO or CSO, and a PS1 game as an `EBOOT.PBP`, which need no conversion |
| 222 | RomM took too long to convert the game | Skiff asked RomM for the converted game for 30 minutes and RomM was still converting it, which a single UMD should never take. RomM may be busy converting others (it converts two at a time unless `ROM_CONVERTO_MAX_CONCURRENCY` says otherwise) or stuck: check RomM's logs, then retry the download; RomM keeps a conversion it finished |
| 223 | The game RomM converted arrived damaged | The whole file arrived, but it is not a valid disc image of the format Skiff asked for (it does not start like one, or its index points past its end), so Skiff deleted it rather than install it. RomM sends no checksum for a converted file, so this check is what catches a broken conversion or a proxy that changed the file. Retry the download; if it keeps happening, check RomM's logs for the conversion |
| 224 | Skiff could not unpack the game's .zip | The whole `.zip` arrived, but Skiff could not take the game out of it: the archive is damaged or encrypted, packs its files with a method other than store or deflate, or its largest file is not a game of this system (an `.nes` file for NES, and so on). Skiff deleted it rather than install it. Check the archive on a computer; [NES, SNES and Game Boy games](08-retro-games.md) says which files Skiff takes |

## Memory Stick errors (300–309)

| Code | Meaning | What to try |
|---|---|---|
| 300 | No Memory Stick | Re-insert it |
| 301 | Not enough space | Delete games you no longer play from `ISO/` |
| 302 | Read/write failure | Back up the card and reformat it on the PSP; cheap microSD adapters sometimes fail |
| 303 | File or folder missing | Usually harmless; Skiff recreates its folders |
| 304 | File larger than 4 GB | The PSP's file system cannot store it; this game cannot be installed as-is |
| 305 | The game's name is taken | Skiff never replaces a file it did not install. **Before the download:** a file with this game's name, and another with the name plus its RomM number (e.g. `Game [1234].iso`), are already in `ISO/`, copied by hand or by another program: move or rename one of them on a computer, then download again. **At the end of a download:** a file appeared under the game's name while it was downloading (for example copied over USB), or Skiff's own earlier copy is no longer the size it recorded: move or rename that one file, then retry the download. Skiff kept what it downloaded, so the retry finishes without downloading again |
| 306 | A save is damaged or unsafe | Skiff checks every save from RomM before it touches the Memory Stick, and refused this one: a file in it is damaged or cut short, it is not a save of this game, or it holds folders or names a PSP save never has (another program may have uploaded it in a different layout). Nothing on the Memory Stick changed. Upload the save to RomM again from a device where the game loads it |
| 307 | A save folder holds something Skiff cannot sync | One of the game's folders in `PSP/SAVEDATA/` holds what a PSP save never does: a folder inside it, a name with letters other than plain English ones, digits and common punctuation, or a name longer than 64 characters; or the game's saves add up to more than 64 folders, 256 files or 64 MB. Skiff leaves those saves alone and does not sync the game. Look at the game's folders on a computer, and remove what the game did not put there |
| 308 | A save restore was finished at launch | Not an error. Skiff was putting a save from RomM (or one of its backups) on the Memory Stick when it was cut short (the PSP slept, ran out of battery or was switched off), and finished it when it started again: the game's save is now the one Skiff was restoring. The save the game had before is kept as a backup |
| 309 | A save restore could not be finished | Skiff was putting a save on the Memory Stick when it was cut short, and the copy it was restoring from is gone or damaged (for example, Skiff's `saves-work` folder was deleted from a computer), so Skiff left the game's save folders as they were. If the game no longer loads its save, restore the game's newest backup in Skiff, which holds the save as it was before |

## Settings errors (400–402)

These concern the settings file, `PSP/GAME/Skiff/config.ini`. Deleting it always works as a last
resort; you will need to pair again.

| Code | Meaning | What to try |
|---|---|---|
| 400 | The file is damaged | Open it on a computer and go to the line Skiff names; look for a line without `=` or a missing `]`, or delete the file |
| 401 | A required setting is missing | Add the setting Skiff names, e.g. `key_file` next to `cert_file` (see [Copy the certificate to the PSP](05-secure-connections.md#3-copy-the-certificate-to-the-psp)) |
| 402 | A setting has an invalid value | Fix the value Skiff names: an address must start with `http://` or `https://`; a file name such as `ca_file` must be a file in the Skiff folder, without folders; each setting may appear only once. On an HTTPS server with no `ca_file` set, `cacert.pem` is missing from the Skiff folder: unzip the release again |
