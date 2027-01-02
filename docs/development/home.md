# Skiff Home on PSP

[Screenshot tour](../guide/screenshots.md) · [Open the interactive gallery](home/index.html) · [Controls and setup](../guide/04-connect-to-romm.md#home-and-the-library) · [Hardware checklist](#psp-1000-checklist)

## Installed games

| Installed offline | Browser shortcut |
| --- | --- |
| ![Offline Cards](home/app-offline.png) | ![Triangle menu with Play as the last option](home/app-shortcut.png) |
| ![Play from details](home/app-play.png) | ![Jugar desde Detalles](home/app-play-es.png) |

Square during startup enters the expanded Installed browser. Home still opens details
on confirm. Triangle expands a shelf or opens the current browser's menu. In the
expanded browser Play appears last for supported games. Settings adds Start offline.
The gallery uses the real controller with synthetic rows and the existing resident
cover slots. It never submits Play. See [Launch Lab](launch-lab.md) for executable fixtures.

## Before and after

These are PSP frame captures with synthetic games. Both versions use the same nine titles
and selection. The first frame uses the original library renderer at `e49ebb9` with a
test-only capture hook. The second uses the new Cards renderer.

| Previous Favourites | Cards |
| --- | --- |
| ![Original list](home/before.png) | ![Cards](home/cards.png) |

## Gallery

The prototype passes synthetic views to the same PSP renderer as the shipping EBOOT.
The artwork, counts, button examples and transfer states below are fixtures.

| Home | Home |
| --- | --- |
| ![Recently installed with Systems preview](home/home.png) | ![Systems](home/systems.png) |
| ![Favourites across platforms](home/favourites.png) | ![Collections with a cached mosaic](home/collections.png) |

| Browsing | Management |
| --- | --- |
| ![List](home/list.png) | ![Download queue](home/downloads.png) |
| ![Detailed](home/detailed.png) | ![PSP and server copies](home/saves.png) |
| ![Game details](home/details.png) | ![Menu overlay](home/menu.png) |

### Game details layouts

Select a frame to inspect the native 480 × 272 capture.

| Scenario | Classic | Showcase | Compact |
| --- | --- | --- | --- |
| Download | [![Download, classic](home/details-classic-download.png)](home/details-classic-download.png) | [![Download, showcase](home/details-showcase-download.png)](home/details-showcase-download.png) | [![Download, compact](home/details-compact-download.png)](home/details-compact-download.png) |
| Play and synced save | [![Play and synced save, classic](home/details-classic-installed.png)](home/details-classic-installed.png) | [![Play and synced save, showcase](home/details-showcase-installed.png)](home/details-showcase-installed.png) | [![Play and synced save, compact](home/details-compact-installed.png)](home/details-compact-installed.png) |
| Offline | [![Offline, classic](home/details-classic-offline.png)](home/details-classic-offline.png) | [![Offline, showcase](home/details-showcase-offline.png)](home/details-showcase-offline.png) | [![Offline, compact](home/details-compact-offline.png)](home/details-compact-offline.png) |
| Long description | [![Long description, classic](home/details-classic-long.png)](home/details-classic-long.png) | [![Long description, showcase](home/details-showcase-long.png)](home/details-showcase-long.png) | [![Long description, compact](home/details-compact-long.png)](home/details-compact-long.png) |
| Missing artwork and metadata | [![Missing artwork and metadata, classic](home/details-classic-missing.png)](home/details-classic-missing.png) | [![Missing artwork and metadata, showcase](home/details-showcase-missing.png)](home/details-showcase-missing.png) | [![Missing artwork and metadata, compact](home/details-compact-missing.png)](home/details-compact-missing.png) |
| Spanish | [![Spanish, classic](home/details-classic-es.png)](home/details-classic-es.png) | [![Spanish, showcase](home/details-showcase-es.png)](home/details-showcase-es.png) | [![Spanish, compact](home/details-compact-es.png)](home/details-compact-es.png) |

[Spanish game options](home/details-options-es.png)

### Game details on a physical PSP, 2 January 2027

A single 222 MHz run of a dedicated release-mode Skiff Offline test build used
synthetic data and the PSP's Spanish controls. These 480 × 272 captures come
from the console's framebuffer. The description is English fixture text.

| Classic | Showcase | Compact |
| --- | --- | --- |
| ![Classic on PSP](details-hardware/Classic.png) | ![Showcase on PSP](details-hardware/Showcase.png) | ![Compact on PSP](details-hardware/Compact.png) |

The test scrolled each description and changed layouts through Triangle → Layout.
All three transitions kept the selected game and cover, reset the scroll position
and closed the menu. The artwork load count stayed at four. File information
returned to the same game and the saved preference ended on Classic.

| Starting layout | Frames including menu and switch | Peak draw time | Longest frame |
| --- | ---: | ---: | ---: |
| Classic | 185 | 5.83 ms | 21.08 ms |
| Showcase | 185 | 7.66 ms | 20.87 ms |
| Compact | 185 | 7.02 ms | 20.55 ms |

The [hardware report](details-hardware/result.txt) recorded zero frames over
33 ms in these three phases. The preceding Cards phase had two, peaking at
33.39 ms. Timing excludes the separate framebuffer exports. This run did
not exercise a live server, launch a game or verify persistence across a reboot.

### Application captures

The following frames use the real browser controller, the PSP browsing thread and an
in-memory transport. The server address and credentials in the gallery are inert fixtures.
These scenes deliberately exercise missing artwork. The Spanish frames keep game 101
selected through all three presentations.

| English | Spanish |
| --- | --- |
| ![Systems from the application](home/app-systems.png) | ![Spanish settings](home/app-settings-es.png) |
| ![Game 101 of 10,000](home/app-library.png) | ![Cards in Spanish](home/app-cards-es.png) |
| ![Menu over the game library](home/app-menu.png) | ![Detailed in Spanish](home/app-detailed-es.png) |
| ![First launch, native PPSSPP 2.0.1 at 960 × 544](home/welcome.png) | ![15 rows in Spanish](home/app-list-es.png) |

## Reproduce

With Docker running and `ffmpeg` on your PATH, run the following from the repository root.

```sh
scripts/snapshots.sh
```

This builds the gallery EBOOT, runs it in PPSSPP and updates changed PNGs in
`docs/development/home/`. The README, [screenshot tour](../guide/screenshots.md) and
interactive gallery share those files. `scripts/dev.sh snapshots` runs the same script.
Review the changes with `git diff --stat` and include the updated PNGs with UI changes.

- Run `scripts/snapshots.sh --check` to compare a fresh render against the documentation.
  A missing or changed frame returns a nonzero exit code and leaves the documentation untouched.
- Run `scripts/dev.sh gallery` to inspect the exported frames and log in `build/gallery/`
  without updating the published screenshots.
- The previous renderer in `before.png` and native PPSSPP window in `welcome.png` are fixed
  references. The tour uses the reproducible `app-welcome.png` for first launch.
- To add a screen, give it a stable capture name in `tests/prototype/gallery.c`, include
  it in the frame list in `scripts/snapshots.sh`, then update the tour and HTML gallery.

### Test Home without a personal server

Run the [integration tests](testing.md#integration-tests) against the pinned RomM container
and its synthetic games. The local server binds to loopback. The command starts with empty
test volumes and fresh credentials, so use it when the disposable server is free.

```sh
scripts/dev.sh romm-up romm-check romm-test romm-down
```

If a check fails, the script stops at that step. Keep the server running for a repeat
with `scripts/dev.sh romm-test`, then run `scripts/dev.sh romm-down` to remove its volumes.
The test client on the host handles HTTPS and the installation paths. PPSSPP runs the
visual checks separately, without bypassing the PSP's ARK entropy requirement.

### Run Skiff Offline on a PSP

This separate release-mode EBOOT works with Wi-Fi off. It generates 10,000 titles per
system in pages and uses 12 original PNGs, missing covers and damaged responses. It
runs Skiff's browser, renderer, cover cache, queue and installer against a synthetic
transport. All test files live under `PSP/GAME/SkiffOffline`, including a private
`stick/` directory for installation targets. Each download writes 256 KiB of dummy data.
Leave the normal installation and its configuration in place.

```sh
scripts/dev.sh offline
scripts/offline-install.sh "/Volumes/PSP 64"
```

The first command runs cold, warm and retry checks on a temporary PPSSPP Memory Stick.
The third run adds 16 synthetic interrupted downloads to the warm queue. It checks all
17 files and installation records, the final queue and the absence of partial files.
The checks also flag UI updates over 33 ms at startup or during phase 4 and require
the renderer to reuse frames during idle time. Logs go to `build/offline/`.

Use the actual mounted volume for the second command. It creates a new directory,
refuses to overwrite a previous test and verifies each copy. Keep the directory name
unchanged. To update an existing copy from this test series, back up and replace only
`PSP/GAME/SkiffOffline/EBOOT.PBP`. Keep the queue, records, test files and artwork.

1. Eject the volume, leave USB mode and launch **Game → Memory Stick → Skiff Offline**.
   Let the sequence finish. START skips to manual browsing.
2. Watch for **Offline test OK**. The checks cover texture reuse, rapid reversals,
   eviction and disk hits, the last of 10,000 entries, all three presentations,
   filtering a mixed collection on its second page and a first install or warm restart.
3. Browse manually. Try reversing direction while covers load and changing view with
   Triangle. Open **Collections → One of each** and use START to test a mixed batch.
   Confirm the summary, then press Square to inspect progress. Try suspend and resume.
4. Use **HOME → Quit**. Launch again to measure a warm start. Quit and reconnect USB.
   Read `result.txt` for the latest run and `skiff.log` for earlier samples in the
   test directory. Remove only `SkiffOffline` when done.

Times cover input through presentation, including the display wait. Reporting between
phases falls outside the frame timer. Heap peaks sample every 30 frames. Interactive
samples cover up to 900 frames each. Cache counters accumulate within a launch.
The CPU clock is recorded at startup. Networking, TLS, pairing, real game formats
and save sync still require separate testing. The offline run omits network memory
and cannot predict the free memory of a connected session.

### Other checks

For the wider test suite and hardware packages, run the following commands.

```sh
scripts/dev.sh psp selftest app-smoke gallery
scripts/dev.sh test asan coverage lint
scripts/dev.sh ui-hardware
```

The prototype is `build/psp/pbp/skiff_gallery/EBOOT.PBP`. It exits on completion and
writes synthetic RGBA captures to its Memory Stick root. Run it with an isolated stick.
The gallery script uses PPSSPPHeadless 2.0 with the software renderer and replacement
fonts. It reads the 480 × 272 framebuffer before presentation, exports PNGs and saves
the run log in `build/gallery/`. It requires the success marker from the EBOOT.
The separate native run used PPSSPP 2.0.1 with the bundled replacement fonts and
Vulkan at 2× window size. Neither run needs a personal RomM server.

The gallery renders an inert pairing example and constructs a connected browser through the test transport.
The client continues to require ARK entropy to start real networking. The existing
app smoke test boots the real first screen. Host tests exercise pairing, server validation,
save decisions and recovery. The old list-control regression fixtures select the compatibility
controller explicitly. The Home tests use the default controller.

## Measurements

These values are emulator observations with the debug EBOOT. PPSSPP clock readings cannot
establish frame times on a PSP-1000. The heap column samples live allocations after the calls
settle, excluding static test artwork, TLS state and the download worker.

| Generated games | Selection after wrap and 20 page advances, zero-based | Live heap in bytes | Resident slots |
| ---: | ---: | ---: | ---: |
| 10 | 9 | 2,033,224 | 7 |
| 100 | 99 | 2,033,224 | 7 |
| 1,000 | 100 | 2,033,224 | 7 |
| 10,000 | 100 | 2,033,224 | 7 |

- 120 frames with five procedural covers averaged 1,656 microseconds to draw in
  the software emulator, excluding presentation and input.
- The artwork test starts at game 11, moves ten places to the right during loading,
  reverses and verifies the selected texture against its cache key. A cold run recorded
  23 completed loads, 7 Memory Stick hits and 16 evictions. Scheduling can change these counts.

### Offline hardware run, 23 December 2026

One cold launch of the release-mode offline test on a physical PSP at 222 MHz
completed all four checks and shut down cleanly. The model and firmware were
not recorded. The synthetic 256 KiB installation succeeded on its first attempt
and matched the expected bytes when read back over USB.

| Phase | Frames | Frames over 33 ms | Longest frame (ms) | Sampled peak heap (KiB) |
| --- | ---: | ---: | ---: | ---: |
| Startup | 169 | 1 | 233.58 | 2,217 |
| Cards and details | 178 | 9 | 33.37 | 2,217 |
| Cache reversal | 348 | 6 | 33.37 | 2,290 |
| 10,000 games and view changes | 351 | 0 | 16.74 | 2,291 |
| Mixed collection filter | 396 | 1 | 50.05 | 2,290 |
| Download | 300 | 8 | 233.55 | 3,241 |
| Interactive, including idle time | 35,119 | 12 | 50.06 | 2,291 |

Interactive samples averaged 59.96 fps over 585.7 seconds. The 33 ms target was
missed during both scripted and manual browsing. The longest update times were
225.29 ms at startup and 215.85 ms during the download. The phase summaries
cannot identify which operation caused each delay.

- 93 completed artwork loads included 30 disk hits and 86 evictions from seven
  slots. Cached reads took 19–37 ms (median 31 ms). For 63 uncached covers,
  fetch plus decode took 227–356 ms (median 254 ms), including the fixture's
  deliberate 120 ms delay. One intentionally corrupt PNG was rejected.
- Interactive heap samples returned to 2,217 KiB. Free system memory stayed at
  700 KiB with a 512 KiB largest block at each checkpoint. The browsing and
  download workers reported at least 27,100 and 25,436 bytes of spare stack.
  The fixture omits Wi-Fi and TLS.

### Warm restart and mixed downloads on the same PSP

The second launch found the existing install. All four initial covers came from
disk. The Cards and details check took 1.24 seconds, down from 3.11 seconds on
the cold run. The separate startup phase took 3.30 seconds, up from 3.04 seconds,
with a 283.63 ms worst frame. The warm run still needs startup profiling.

The **One of each** batch installed seven 256 KiB files across all seven systems
in 29 seconds. Each job finished on the first attempt. The destinations, queue
and manifest entries, CRCs and file contents matched for all eight installations
including the original PSP file.

Interactive sampling included idle time, browsing and the batch. Across 5,524
frames the mean was 59.63 fps, with 30 frames over 33 ms and a 33.38 ms maximum.
Heap samples peaked at 3,307 KiB and returned to 2,217 KiB. No suspend was
attempted in this run.

### Suspend during a mixed batch

On the next launch Skiff reconciled all seven removed downloads and retained
the original PSP file. Suspending during **Ocean crossings** exposed a race.
The worker continued to run after the suspend notification while the Memory
Stick refused I/O. Sixteen jobs failed with error 300. The remaining 19 of 35
completed and matched the synthetic payload. The first job left a complete
256 KiB partial file and a valid checkpoint.

The worker now waits for resume and probes the queue file before retrying.
A host regression simulates nine seconds of unavailability, including a delay
after resume. On a copy of the interrupted stick, PPSSPP recovered all 16 jobs
and verified all 36 installed files.

**Hardware verification, 24 December 2026.** The updated Skiff Offline recovered
all 16 failed jobs on the original PSP. During the first of two suspend cycles,
job 16 stopped after receiving 224 of 256 KiB. The worker waited eight polls
for storage, then completed the job on its second attempt before starting job 17.
The second suspend occurred during interactive use. Both power counters reached
two and both worker threads stopped cleanly.

The 35 collection files and original PSP test file matched their expected paths,
bytes and CRCs on USB readback. No partial files remained. All 43 queue entries
were complete, including seven historical downloads removed before this run.
The offline transport simulates reconnecting. Real Wi-Fi and TLS recovery still
need a connected test.

The heap peaked at 3,241 KiB during retries and returned to 2,217 KiB. Across
16,600 interactive frames, including idle time, the average was 59.97 fps.
The only two interactive frames over 33 ms were in the sample containing the
second resume. The longest frame was 717 ms at startup and 267 ms in the retry
phase. The phase timings cannot isolate the cause of those stalls.

Only Skiff Offline automatically retries previous error 300 downloads in its
private test directory during phase 4. In the regular app, use Retry for jobs
that had already failed before the update.

For a separate suspend test, start a download from a different collection if
the previous batch is already installed. Briefly flick the power switch while
the queue shows an active transfer. Wait for sleep, wake the PSP and allow the
queue to settle before quitting. New offline reports include cumulative
`suspends` and `resumes` counts and the callback registration slot (`power_slot`).
A negative slot means the firmware did not register the power callback.

### Frame stalls on 24 December 2026

Startup now loads local records and reconciles installations on the browsing thread.
That thread also refreshes free space and saves individual queue changes. The UI
continues polling input at each vertical blank and redraws when the view changes,
during motion and system dialogs, and on wake. The `draws` counter in each offline
summary reports how many frames submitted drawing commands.

PPSSPPHeadless 2.0 ran both builds against separate copies of the same offline
data. The last two rows use the saved PSP queue with 43 jobs, 20 installed
files, 16 interrupted transfers and one resume checkpoint. All times are maxima
for a single frame in milliseconds. Startup still waits for the records to load.

| Phase | Before | After | UI update before | UI update after |
| --- | ---: | ---: | ---: | ---: |
| Cold startup | 66.73 | 16.68 | 64.93 | 0.88 |
| Warm startup | 100.10 | 16.68 | 82.79 | 0.93 |
| First 256 KiB installation | 66.73 | 16.68 | 50.65 | 1.20 |
| Startup with the saved queue | 116.78 | 16.68 | 113.51 | 1.43 |
| Recovery of 16 jobs | 100.10 | 16.68 | 85.93 | 0.74 |

In the saved replay, the retry phase went from 16 frames over 33 ms to zero.
Skiff drew 279 of 3,139 frames during recovery and 12 of 180 on idle Home.
All 36 files matched the expected contents. The queue and manifest writers now
save the encoded JSON directly, avoiding separate 128 KiB and 640 KiB copies.
The replay's sampled heap peak fell from 3,336 KiB in the first asynchronous
build to 3,220 KiB, then settled at 2,184 KiB. The baseline peaked at 3,207 KiB.

### Hardware follow-up on 24 December 2026

Skiff Offline completed all four checks and shut down cleanly on the PSP at
222 MHz. Both builds used the same Memory Stick with 36 installations and
43 completed queue entries. The previous run completed startup before the
player skipped the remaining checks.

The longest startup frame fell from 1,067.74 ms to 33.36 ms. The longest
UI update in that phase fell from 1,061.33 ms to 3.81 ms. The entire scripted
startup phase, including a fixed pause on Systems, took about 4.14 s versus
4.24 s previously. The first free-space query still took 1.68 s in the background.

| Phase | Frames | Frames over 33 ms | Longest frame (ms) |
| --- | ---: | ---: | ---: |
| Startup | 245 | 3 | 33.36 |
| Cards and details | 75 | 5 | 33.37 |
| Cache and direction reversals | 305 | 1 | 33.36 |
| 10,000-game library | 258 | 0 | 16.74 |
| Mixed collection and platform filter | 282 | 1 | 50.04 |
| Existing installation | 55 | 0 | 17.49 |
| Interactive, including idle time | 5,738 | 0 | 20.13 |

During the 95.6 s interactive session the PSP polled at about 60 Hz and
redrew 385 frames. The sampled heap stayed at 2,217 KiB in all seven
interactive samples. Across the run, 33 of 48 artwork loads came from the
Memory Stick, with 41 evictions and seven resident slots.

The filter phase recorded a 35.21 ms UI update. The per-phase maxima do
not identify which operation caused the delay. Nine other frames exceeded
33 ms by less than 0.4 ms. Further testing should isolate the slow update
and measure a fresh transfer and a separate sleep and wake cycle.

The installation already existed, so this run skipped the transfer. Neither
power counter advanced. USB verification matched all 36 files across seven
systems against the synthetic payload and recorded CRCs. No partial downloads
remained. Both the queue and installation manifest were byte-identical to
their copies from before the update.

### Mixed collection timing

The original Filter phase included opening Collections, opening a 35-game
mixed collection, moving to the last page, opening options, applying a system
filter and returning through Collections to Favourites. Skiff Offline now
records the longest UI update in each of these seven steps in `result.txt`.
The `Mixed update peaks (us)` line is written after all seven steps finish.
These timings exclude rendering, waiting for vertical blank and time spent
waiting between frames for a response.

The 50.04 ms hardware frame coincided with a phase in which the diagnostic
log filled. In the saved PSP session the buffer held 8,173 of 8,192 bytes
just before the 61-byte entry for the Collections response. That entry
triggered a synchronous write on the UI thread. The old report cannot
identify the exact frame that incurred the write.

On the standard PPSSPP stick, the buffer filled later, while paging. The
browsing thread now writes batches at 75% capacity before publishing a
result. Peak UI update times for the full mixed collection sequence were
as follows, in milliseconds.

| PPSSPP stick | Before | After |
| --- | ---: | ---: |
| Cold | 12.121 | 0.979 |
| Warm | 12.135 | 0.990 |
| Retry fixture | 12.304 | 0.996 |
| Copy of the PSP cache after the hardware test | 1.111 | 1.112 |

With the copied cache, the buffer had already filled during the preceding
phase report. The three standard runs check for an 8 ms UI update budget
per step in the pinned emulator.

### Mixed collection hardware retest on 24 December 2026

On the same PSP at 222 MHz, the longest frame in the Filter phase fell from
50.036 ms to 16.717 ms. All 283 frames stayed below 33 ms. The longest
UI update fell from 35.207 ms to 2.438 ms. Peak draw time stayed near 14.43 ms.
The test loaded both pages of the 35-game collection and returned five games
after applying the platform filter.

| Step | Peak UI update (ms) |
| --- | ---: |
| Show Collections | 1.442 |
| Open the collection | 2.438 |
| Move to the second page | 2.234 |
| Open and navigate options | 1.238 |
| Apply the platform filter | 2.070 |
| Return to Collections | 1.510 |
| Return to Favourites | 2.272 |

The 50 ms stall did not recur in this run. Nine frames in other phases
exceeded 33 ms, three at startup, five in Cards and one in the cache test.
All nine finished within 33.37 ms. The interactive phase was mostly idle.
The queue and manifest were unchanged and all 36 files passed USB readback
and CRC checks. This run used the offline transport.

### Cards and Details renderer checks

The Cards test opens the first game and returns to the shelf. The
`Cards draw (us)` line in `result.txt` reports peak draw time for each screen,
followed by redraw counts and counts of redrawn frames over 33 ms. The two
counts in each pair follow the same order, shelf first and Details second.
The full phase summary also counts frames that waited without redrawing.

| PPSSPP draw time | Before (ms) | After (ms) |
| --- | ---: | ---: |
| Home, mean of 120 gallery draws | 1.656 | 1.304 |
| Cold startup, peak | 2.883 | 2.809 |
| Cold Cards shelf, peak | 2.180 | 1.923 |
| Cold Details, peak | 3.184 | 3.048 |
| Warm startup, peak | 3.005 | 2.809 |
| Warm Cards shelf, peak | 1.832 | 1.543 |
| Warm Details, peak | 3.237 | 3.099 |

The PSP renderer batches up to 32 adjacent rectangles in the existing
display list, skips blending for opaque batches and covers, and draws
native-width covers in narrow strips. Short ASCII labels take a direct
path to the firmware font. Other strings retain the UTF-8 path. The
seven resident covers, worker count and clock settings are unchanged.

Run `scripts/snapshots.sh --check` for the Home benchmark and pixel checks
and `scripts/dev.sh offline` for cold, warm and recovery runs. All 23
screenshots matched. A separate PPSSPP replay of the PSP's synthetic
library preserved the queue and installation records.

### Renderer hardware retest on 24 December 2026

Both runs used the same PSP at 222 MHz with seven artwork slots, a warm
cache and 36 synthetic installations. The Cards phase includes opening
Details, then returning to the shelf.

| Phase | Peak draw before (ms) | Peak draw after (ms) | Frames over 33 ms before | Frames over 33 ms after |
| --- | ---: | ---: | ---: | ---: |
| Startup | 15.141 | 15.051 | 3 | 3 |
| Cards including Details | 20.092 | 19.917 | 5 | 3 |
| Cache | 15.881 | 15.697 | 1 | 1 |
| 10,000 games | 14.078 | 13.949 | 0 | 0 |
| Mixed collection filter | 14.435 | 14.266 | 0 | 0 |
| Installed game check | 13.376 | 13.154 | 0 | 0 |

The new counters located all three slow Cards frames on the shelf
(20 redraws, 19.917 ms peak draw). Details had four redraws with a
7.347 ms peak. This reverses the relative cost seen in PPSSPP. The
previous hardware run measured the combined phase only.

Across the automatic sequence, 7 of 1,218 frames exceeded 33 ms,
down from 9 of 1,222. The longest frame took 33.376 ms. With only one
run per build, the small difference could reflect normal timing variation.
Peak heap use held at 2,409 KiB and free system memory at 700 KiB.
The queue and manifest matched the backups byte for byte. All 36 files
across seven systems passed size and CRC checks over USB. The test
completed and both workers shut down cleanly.

### Launcher measurements, 24 December 2026

Using the same `psp-gcc` and `psp-nm` method as below, against `f9b895a` and
the launcher branch, the app grew from 590,200 to 590,552 bytes and the queue
from 125,056 to 125,064 bytes. Together they add **360 bytes**. The manifest
remains 376,848 bytes and the eight cover buffers remain 563,328 bytes.
The new validation request reuses the caller. The launcher adds no threads,
changes no clocks and retains the three pages of 25 entries.

The first integrated USB report contained seven complete ten-second intervals
across the ISO, CSO and PS1 sessions, totalling 4,193 frames. Six intervals
had a reported maximum of 16 ms. One frame during the PS1 session took
133 ms (119 ms update, 2 ms draw, 11 ms present, reported in whole ms).
The diagnostic did not record which button was pressed. The spike occurred
about 33 seconds before the launch request. The [View timing test](#view-timing-test)
reproduced a 133 ms frame when saving a preference on the UI thread.

Sampled heap was 2,152 KiB and system free memory was 732 KiB, including a
512 KiB largest block. The caller had at least 28,532 bytes of stack remaining
at the samples. No download worker was running. These are periodic samples
with four local games, no artwork and time spent idle. They cannot establish
a peak during handoff or a speedup over the automatic 10,000-game sequence.

### View timing test

The probe uses four in-memory records in a separate app folder. It samples
420 navigation and menu frames, 156 frames closing View with Back, and 156
frames confirming changes through Cards, List and Detailed. It collects the
confirm update times in RAM, then writes `result.txt` after teardown. The
diagnostic log times `skiff_config_save` separately. Slow frame entries include
the screen before input and the action mask. Screen 4 is Library and `0x40`
means Confirm.

On 25 December 2026 the PSP-1000 ran the background build first, then the
original build. Both reported 333 MHz at teardown. The offline probe leaves
the clock alone. The 222 MHz browsing baseline above uses a different workload.

| PSP-1000, ARK-5 on 6.61 | UI write | Background write |
| --- | ---: | ---: |
| Six confirm updates, range | 108.302–155.352 ms | 0.651–0.988 ms |
| Median confirm update | 109.739 ms | 0.652 ms |
| Longest frame during change | 166.837 ms | 16.759 ms |
| Change frames at least 33 ms | 6 / 156 | 0 / 156 |
| Slow navigation or Back frames | 0 / 576 | 0 / 576 |
| Write time reported by Skiff | 107–154 ms | 118–176 ms |

All six writes succeeded in each build. Each original write coincided with
a slow Library Confirm frame, including a 133 ms frame with 115 ms spent
in the update. That makes a preference write a plausible explanation for
the earlier spike. The earlier log cannot establish which action caused it.
The fixed build stayed below 17 ms for all 732 measured frames, including
the frames while writes finished. Both ten-second samples showed 2,152 KiB
of heap in use and 732 KiB of free system memory.

The [Field Test](field-test.md) repeated the background run
on 27 December 2026 with a clock check after each frame. All 732 samples
reported 222 MHz CPU and 111 MHz bus. None reached 33 ms.

| PSP-1000 at 222 MHz | Frames | Longest frame | Longest update |
| --- | ---: | ---: | ---: |
| Navigation and menus | 420 | 16.722 ms | 0.908 ms |
| Cancel | 156 | 16.707 ms | 0.828 ms |
| Change view | 156 | 16.738 ms | 1.352 ms |

Confirm updates took 0.970–0.978 ms while the six successful background
writes took 176–183 ms each. The two memory samples reported 2,152 KiB
heap and 732 KiB free system memory. The log also recorded a 183 ms gap
in setup before the first timed trial. This interval included the clock
adjustment and test data setup. The original probe did not time those
steps individually. The first write finished about 1.8 seconds later.

| PPSSPPHeadless 2.0 at 222 MHz | UI write | Background write |
| --- | ---: | ---: |
| Six confirm updates, range | 37.352–37.410 ms | 0.347–0.348 ms |
| Longest frame during change | 50.050 ms | 16.684 ms |
| Change frames at least 33 ms | 6 / 156 | 0 / 156 |
| Slow navigation or Back frames | 0 / 576 | 0 / 576 |
| Write time reported by Skiff | 37 ms | 36–37 ms |

The write still completes all three device flushes on the existing browsing
thread. The [timing probe](testing.md#view-timing-on-a-real-psp) checks the
fixed path in PPSSPP before installation.

### Fixed allocation comparison

I compiled size probes against the baseline and current headers with `psp-gcc` and
read the resulting symbol sizes with `psp-nm -S -t d`. Each probe is a byte array
sized with `sizeof` for the relevant type. Counts include the objects below once.
The client already includes the view, browser state and page slots.

| Allocation | Before, bytes | After, bytes | Increase, bytes |
| --- | ---: | ---: | ---: |
| `skiff_app` | 540,912 | 590,200 | 49,288 |
| `skiff_jobs`, including staging | 112,768 | 125,056 | 12,288 |
| `skiff_install_manifest` | 290,832 | 376,848 | 86,016 |
| `skiff_cover` buffers | 140,832 | 563,328 | 422,496 |
| Save state and both views | 222,816 | 222,816 | 0 |
| **Total** | **1,308,160** | **1,878,248** | **570,088** |

The increase is 472.7 KiB plus 84 KiB of optional installation metadata. This comparison
excludes allocator overhead, temporary snapshots, network responses and decoder scratch space.
Measure peak consumption with downloads and save sync running on hardware.

- Seven RGB565 textures plus the worker buffer occupy 563,328 bytes including alignment.
  The three page slots hold at most 75 summaries. Each page has 25 bounded cover paths.
  The separate local order index occupies 1,024 bytes.
- The optional title, system and cover fields reserve 168 bytes per installation, or
  84 KiB across 512 records before struct padding. A transient snapshot also contains
  these fields. A maximally escaped manifest can omit this metadata on save to keep
  the original 640 KiB file limit. Old records use their path and filename until enriched.
- Skiff keeps 64 disk slots. List view skips speculative image loads. Cards warms up to
  three items in either direction after 150 ms without movement. Detailed warms one
  neighbour per side. Recent installations and Downloads only look for cached artwork.
- Under allocation pressure Skiff accepts fewer resident textures. A decode that runs
  out of memory halves the remaining slots. Zero slots leaves titles and built-in graphics.

## PSP-1000 checklist

Use the diagnostics ZIP from `dist/`. It contains the optimized client, its CA bundle and
licences. It enables debug logging for this build only. Preserve the existing configuration
and back up saves before testing conflicts. Avoid publishing logs with private server details.

- [ ] Record model, firmware, ARK version, Memory Stick, Wi-Fi conditions, library size and free space.
- [ ] Compare first connection and repeat startup. Test first launch, the keyboard, Wi-Fi picker and QR pairing.
- [ ] Check the actual firmware font in English and Spanish and both Cross/Circle conventions.
- [ ] Test Home with no installs and with more than 12. Remove a test game and verify reconciliation on restart.
- [ ] Navigate all seven systems and mixed Favourites, regular and smart collections. Test missing permissions.
- [ ] Hold directions, reverse rapidly, wrap across page boundaries and open details before the cover arrives.
- [ ] Cycle the three presentations repeatedly. Return from details, menu, Settings, Downloads and PSP Saves.
- [ ] Compare cold and warm cover loads. Test missing and damaged PNGs, a full stick and clearing the artwork cache.
- [ ] Queue a small mixed selection, check each destination and browse while converting, downloading and unpacking.
- [x] Suspend and resume on hardware during a synthetic transfer, recover the batch and verify the installed files.
- [ ] Test live Wi-Fi interruption, suspend and resume, transfer recovery, cancellation and manual retry with RomM.
- [ ] Test a synthetic PSP save conflict, restore a backup and verify that emulator saves stay separate.
- [ ] Browse for at least 30 minutes. Compare early and late `stats:`, `slow frame:`, `artwork:`
  and `cover:` entries in `PSP/GAME/Skiff/skiff.log`. Track the sampled heap peak, free system memory,
  largest free block, worker and browser stack headroom, cache hits, evictions and fetch/decode latency.
- [ ] Check next-frame input, 60 fps during ordinary browsing, no artwork stalls over 33 ms and stable memory
  once the cache is full. Compare the same sequence on the regular release build to assess logging overhead.
