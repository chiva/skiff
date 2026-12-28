# Skiff Field Test

Use a PSP-1000 with ARK-5 and the same Mac and LAN for this session. The
tests cover the launcher with a live worker, TLS and real Memory Stick I/O.
Keep [Launch Lab](launch-lab.md) for the control runs in normal game folders.

## Prepare a fresh session

The server is disposable. Starting `romm-lan` replaces that checkout's previous
test server and database. Check for other sessions first. Use a trusted LAN
while its HTTPS ports are open. Plain HTTP stays on the Mac. Leave the Mac
awake and keep the same network address until the end of the session.

Run `scripts/dev.sh launch-lab` only if there is no matched, verified lab
build already. Repacking the homebrew can change its checksums.

```sh
SKIFF_PAYLOAD_BYTES=33554432 SKIFF_LAN_PLAIN_HTTP=0 scripts/dev.sh romm-lan field-seed field-test view-222
bash tests/hardware/field/install-check.sh
scripts/field-test.sh install "/Volumes/PSP 64"
```

Eject safely before leaving USB mode. The installer refuses existing targets.
Test builds keep the sailboat icon and omit the XMB background so that
the selected title stays visible. The normal release keeps its artwork.
It reads back all six fixtures over HTTPS with the local test CA, checks the
server session and verifies the files on the stick. The only new locations are

- `PSP/GAME/SkiffView222` for the automatic timing run.
- `PSP/GAME/SkiffField` for the app, queue, manifest, cached artwork, log and
  configuration. Only the test CA and server address ship with it. Pair this
  copy exclusively to the temporary local RomM.
- `SkiffField` at the card root for games and a synthetic 512 KiB save.
  Even save recovery uses this private tree. The app does not point at the
  player's actual savedata, install folders or Skiff configuration.

The test app restricts execution to the exact paths, sizes and CRCs of the
homebrew fixtures. Never select Play on transfer, save or conversion data.
The PSP programs still write their own reports under `SkiffLaunchLab` as in
the control tests. POPS itself may use the lab's existing `SLUS98764` virtual
cards in the real savedata folder. The PS1 program does not save. Skip POPS
if the lab ID is in use by anything else.

## Console checklist

Record the result of each step, the screen and any error code. Use the
console's usual confirm and Back buttons. Keep WLAN off through step 3.

1. **Skiff View 222** runs unattended for about 20 seconds and exits to XMB.
   It waits six seconds after startup and the free-space check, then requests
   a lower clock once if the CPU is above 222 MHz. It checks CPU and bus
   clocks on each measured frame and attempts to restore their original
   values on exit. Require six successful saves, all samples at 222/111 MHz
   and zero slow frames. A refused clock change invalidates the comparison.
   After timing ends it renders a fixed Spanish font chart offscreen and
   saves it to `PSP/GAME/SkiffView222/font.rgba`.
2. **Skiff Field Test** opens Installed. Expect Recovery, Update, Invalid and
   Retro. Missing was removed at startup. Select **Field Invalid → Play** for
   the damage warning. Opening details alone does not read the file. The
   diagnostic log should record a damaged-file validation for ROM 990001.
   On the first Spanish warning per run, wait two seconds before dismissing.
   Check the strokes of **h** and **ñ** in the first rendering. The test saves
   three crops of the message band in `PSP/GAME/SkiffField/warning.rgba`.
   No other messages or screens trigger capture. Exclude the capture and
   extra redraws from frame timing.
   Open **Field Retro → Installation** for the NES path.
   Try Cards, List and Detailed. Suspend briefly while idle, wake, navigate
   and check that the view survives a restart.
3. **Field Recovery → Play** validates a good ISO and shuts down the app.
   The test deliberately returns `0x534B0001` before invoking ARK. Press
   **START** to rebuild the app offline and verify that the list works.
   This checks the actual recovery screen and restart. A genuine returned
   firmware error is still a separate hardware case. Quit with HOME.
4. Hold **L** while opening **Skiff Field Test** again. Release at startup.
   This run switches English and Spanish and disables both launch capabilities
   for the session. Check **Why unavailable?** on Field Update. Firmware and
   entropy detection remain unchanged. Quit and reopen normally.
5. Turn WLAN on and use **Square** from Installed or start normally. Select
   the home network. At pairing, run `python3 scripts/field-pair.py` on the
   Mac and enter the eight characters from the PSP at the hidden prompt.
   It approves the usual Skiff scopes on the temporary server over loopback.
   Keep the code, credentials and config file private.
6. On Home, check Recently installed, Systems, Favourites and **Collections →
   Field Tests**. Let several PNG covers load. Check the filter, sorting,
   free space and navigation. Choose **Field Update** from the PSP system
   browser. Check the footer as details arrive. Downloads and Back should
   stay still. Options should appear once the menu is ready. Expect Play
   plus Triangle → Update. Cancel the update once.
   Launch the existing copy while online and time confirm to the ISO success
   screen. Expect the ISO label and 262,144 verified bytes. Return to XMB.
7. Reopen online, perform the update, check that Update becomes Replace,
   and cancel or complete a replacement. Download **Field Download** (CSO),
   **Field Missing** (ZSO) and **Field POPS** (PS1). Confirm storage and
   installed status after each. Use Triangle → Play from expanded Favourites,
   details from the collection and Recently installed across these games.
   Check the PSP labels and the moving PS1 bar, then HOME → Quit. Each real
   handoff ends Skiff. Record latency separately for each.
8. Start **Skiff Test Payload** (32 MiB), check Progress and queue another
   small download. While the payload is active choose Play on a different
   installed homebrew. Cancel once, verify progress continues, then choose
   Pause downloads & play. Reconnect after quitting and verify that the
   transfer resumes and both jobs complete. Also test sleep and wake during
   a transfer and a short WLAN interruption. Never remove the stick.
9. Start **Skiff Convert Slow** and try Play on Field Update during conversion.
   Expect a wait message. Verify completion and retry. Open **Skiff Save Disc**
   and use Triangle → Sync save for the private `SKIF00002` save. Verify
   Synced and recheck after restart. During a save operation, selection must
   remain blocked or ask to wait. Never force shutdown during a write.
   For a restore round trip, after upload quit normally and move only the
   private `SkiffField/PSP/SAVEDATA/SKIF00002DATA00` folder to a backup on
   the Mac. On reconnect choose the RomM copy for the deleted test save,
   then compare the restored file with the staged original. Keep the backup.
10. Start with WLAN off, then with Square during startup. Check cached art,
    offline launch and reconnect. With WLAN on, test an unreachable server
    by temporarily stopping only the disposable proxy, then resume it and
    reconnect. Repeating Field Recovery online checks that teardown releases
    the worker and network before a restart. Confirm a subsequent real launch.
11. With WLAN on, enable **SELECT → Settings → Start offline**. Quit with
    HOME and reopen normally. Verify Installed opens without connecting,
    then restore the previous setting before quitting.

## Readback and cleanup

```sh
scripts/field-test.sh results "/Volumes/PSP 64"
```

To compare the firmware font with the emulator, use the same raw frame
conversion as the screenshot gallery. The PPSSPP sample comes from
`build/psp-release/pbp/skiff_view_222/results/font.rgba`.

```sh
ffmpeg -v error -f rawvideo -pixel_format rgba -video_size 480x272 \
  -i "/Volumes/PSP 64/PSP/GAME/SkiffView222/font.rgba" -frames:v 1 -pix_fmt rgb24 build/field/font-psp.png
```

Rows 1 and 12 repeat the app's normal body style. Rows 2–7 use scales
0.50, 0.55, 0.625, 0.65, 0.70 and 0.75. Rows 8–10 use a quarter-pixel,
half-pixel and integer baseline respectively. Row 11 uses the native size.
Inspect the strokes of `h` and `ñ` and the accent marks at integer zoom.

The Field Invalid capture is a 480 × 72 RGBA image with three 24-pixel
bands. The top band is the first displayed warning. The middle band
is an ordinary redraw. Both are rendered before file I/O. The bottom
band follows an explicit graphics texture cache flush. The first version
stays on the display. The two comparison renders are offscreen. Check for
a fresh successful capture in the log. The results script compares visible
RGB pixels in each pair of successive bands. Expect zero differences.

```sh
ffmpeg -v error -f rawvideo -pixel_format rgba -video_size 480x72 \
  -i "/Volumes/PSP 64/PSP/GAME/SkiffField/warning.rgba" -frames:v 1 -pix_fmt rgb24 build/field/warning-psp.png
```

Compare launch formats, TLS and worker state, slow-frame actions and memory
samples with the observed screens. Inspect the private queue and installed
records for completion. The results script compares homebrew downloads
with `build/lab/card`, checks the large payload's CRC and decompresses
the slow conversion CSO to compare its SHA-1 with the seed ISO. Do not
print `config.ini`, `romm.env` or `romm.json`. A saved log entry shows an attempt. Only the
homebrew result screen or a fresh target report confirms execution.

After the final readback, run `scripts/dev.sh romm-down` to close the LAN
ports and delete this test server's volumes. The three dedicated folders
can be removed after retaining results. Keep all normal Skiff folders, lab
fixtures and real savedata. ARK-4, PSP Go internal storage and a real
firmware failure remain separate checks requiring matching conditions.
