# Architecture

## Goals and constraints

- Runs on a PSP-1000: 333 MHz MIPS (Allegrex), 32 MB RAM, 802.11b Wi-Fi, FAT32 Memory Stick.
  Later models have 64 MB; Skiff sets `MEMSIZE=1` in PARAM.SFO to use it (PPSSPP reports a 57 MB
  heap with it).
- Talks to RomM 5.3+ over its REST API, with HTTPS and optional client certificates.
- Usable by people who are not technical: every failure becomes a sentence and a code, in the
  PSP's system language.
- Extensible to other platforms (PS1, emulated systems) without touching the core.
- A download can take most of an hour (a PSP-1000 downloads at about 3.3 Mbit/s over HTTPS, see
  [Hardware findings](hardware-findings.md)), so everything is designed around long,
  interruptible transfers.

## Layers

```text
  ┌──────────────────────────────────────────────────────────────┐
  │ app/        screens, state machine, input (UI thread)        │
  ├──────────────────────────┬───────────────────────────────────┤
  │ ui/  GU + intraFont      │ installers/  platform plugins     │
  ├──────────────────────────┴───────────────────────────────────┤
  │ jobs/    download worker thread, job queue, persistence      │
  │ romm/    typed RomM API client      saves/  SAVEDATA archives│
  ├──────────────────────────────────────────────────────────────┤
  │ net/     transport interface, TLS config, entropy source     │
  │ storage/ logical roots, atomic writes, free space, manifest  │
  │ config/  config.ini, schema migrations                       │
  │ i18n/    message catalogues        log/  redacted log file   │
  ├──────────────────────────────────────────────────────────────┤
  │ core/    errors, version, self-test                          │
  ├──────────────────────────────────────────────────────────────┤
  │ platform/psp  sce*, ARK calls   │ platform/host  TLS hooks    │
  └──────────────────────────────────────────────────────────────┘
```

Only `src/platform/psp/` includes PSP SDK headers. Every other layer compiles on the host, which is
what makes it unit-testable and lets sanitizers run over it.

Status: `app/` (screens and state machine, host-tested, and run on the PSP by `src/platform/psp/app_main.c`), `core/`, `config/` (`config.ini`), `log/` (`skiff.log`), `i18n/` (English and Spanish
text), `net/` (transport, TLS entropy source), `romm/` (version check, platforms, ROM pages),
`storage/` (the storage seam, logical roots, free space, safe names), `cover/` (PNG covers decoded
and scaled down for the screen, see [Covers](#covers)), `install/` (the PSP
installer and `installed.json`), `jobs/` (resumable downloads, the download queue and its retry
policy), `saves/` (the `PARAM.SFO` reader, save units, RomM's `content_hash` with Skiff's own MD5,
staged restores, backups and the sync baseline; see [Saves](#saves)), `ui/` (input, list, text fitting and progress models) and `platform/psp/` (lifecycle,
network stack, TLS hooks, the GU renderer, the system dialogs) exist. The other layers arrive with the
[roadmap](roadmap.md) phases that need them.

## Threads, power and suspend

- **UI thread** handles input, drawing and system dialogs. It polls once per vertical blank.
  A settled screen keeps the displayed buffer until input or new data changes the view.
  Transitions, active dialogs and the first frame after wake always redraw.
  A Wi-Fi join takes 7 to 13 s on a PSP, so the UI thread starts it and looks at it once per frame
  (`skiff_psp_net_connect_start()` and `skiff_psp_net_connect_poll()`, `src/platform/psp/net_psp.h`)
  while it keeps drawing; the worker's blocking `skiff_psp_net_connect()` is a loop over the same
  two calls. The profile to join is the one the network picker last connected through, found by
  its name (`skiff_psp_net_connected_profile()`; with two profiles of the same name, the first).
- **Browsing thread**: runs the app's requests to RomM (connection check, platform, library pages,
  a game's details, pairing, save sync, games sent from RomM), one at a time
  (`src/platform/psp/call_psp.h`). The thread starts during startup with a 32 KB stack
  at the download worker's priority. It reads configuration, starts logging, restores
  the queue, reconciles installations and checks for interrupted save restores while
  the UI keeps the starting screen visible. Later free-space counts use the same thread.
  The UI retains the last reading until the next one arrives.

  The UI normally copies request inputs into the call and takes results after the
  completion poll (`src/app/app_call.c`). Startup owns the new objects until that poll.
  Queue edits borrow the selected game and a stable queue snapshot. The UI defers
  event processing during the commit and permits scrolling the existing Downloads
  list. Back can withdraw a pending edit while another call still owns the thread.
  Batch planning copies the manifest under its lock. Leaving a remote request's screen
  drops its result and asks the transfer to stop. Changing server or pairing again
  waits for the current call to finish.
- **Worker thread**: runs one job at a time (a download) from a persistent queue
  (`include/skiff/jobs.h`, `skiff_jobs_run_one()`), and posts progress and results to the UI as
  events: a small ring of state and recovery events, oldest dropped if the UI falls behind, and
  only the latest progress per job (bytes, size, speed). Both threads share the queue through lock
  hooks and two locks. The state lock guards what the UI reads every frame (the jobs, events,
  progress) and is held only for moments. The commit lock is held for a whole change that saves
  the queue file: the change is made to a copy, the copy is saved without the state lock, and only
  then does the UI see it. So the UI never waits for the Memory Stick (on hardware it waited 113 ms
  for a save at the end of a job before this split), and the queue never shows what a restart would
  undo. The runner holds neither lock during a transfer. Modules hold no global mutable state, so
  a job owns its transport and file handles.
- The PSP kernel schedules by priority without time-slicing equal priorities, so the worker runs
  at a lower priority than the UI (`SKIFF_PSP_WORKER_PRIORITY` 0x30 against the main thread's 0x20,
  `src/platform/psp/jobs_psp.h`): the UI waits for every vertical blank and draws first, and the
  worker downloads in the time left. The worker's stack (`SKIFF_PSP_WORKER_STACK_BYTES`, 32 KB) comes
  from the same memory as the network modules, about 148 KB once joined in blocks of at most
  80 KB; on a PSP the worker used 12 KB of it, downloads and recoveries included, in the jobs probe
  and in the app
  ([hardware findings](hardware-findings.md#worker-thread)). The queue's two locks and the log each
  have their own semaphore-backed mutex (the queue logs while it holds its commit lock); rejoining or reloading the
  network can take a further lock other threads share. Quitting asks the runner to stop and waits
  up to 5 s for the thread; a join still in progress is left to the process exit.
- **Power**: during a job, `skiff_psp_keep_awake()` (`scePowerTick(PSP_POWER_TICK_SUSPEND)`, at
  most every 5 s) keeps the PSP from auto-sleeping, but not the screen on: the firmware still turns
  the backlight off at the player's Backlight Auto-Off. While the worker has a download queued or
  active (`skiff_app_downloading()`), the UI thread shortens that time to 60 s
  (`skiff_ui_backlight_off_s()`, set through `sceImposeSetBacklightOffTime()` in
  `src/platform/psp/backlight_psp.c`, a user-mode call). It leaves alone a player's "never" or a
  shorter time, and puts the player's time back once nothing is left to download, and first thing
  when Skiff quits. A crash can leave the short time until the next power cycle, which brings the
  player's back ([hardware findings](hardware-findings.md#backlight)). The button that lights the
  screen again reaches Skiff too, so `skiff_ui_wake_filter()` holds back a press that comes after
  the off time without one, until every button is up: X never confirms on a dark screen. The
  system dialogs (keyboard, network picker) read the buttons themselves, past that filter, so while
  one is open the player's time stays. A refused change leaves the time alone from then on, but
  quitting still tries to put the player's back. A power callback on the same thread as the
  HOME-menu callback counts suspends and resumes (`src/platform/psp/lifecycle.c`): on resume the
  Wi-Fi connection is gone, so the job reconnects and resumes from the `.part` file instead of
  failing.
- The Wi-Fi switch and the HOME menu are ordinary interruptions with the same resume path. A
  download's stop hook asks the network layer whether the connection still stands
  (`skiff_psp_net_online()`: switch, access point) and whether a suspend happened, so an attempt
  ends soon after instead of at the 30 s stall timeout. Recovery waits for the switch, rejoins the
  profile (or reloads the network modules if that fails) and starts a new transport.
- **Name lookups** are bounded: curl on the PSP has no resolver thread and runs without signals,
  so its own lookup cannot time out (a 0.2.0 request waited 4.5 minutes). Every PSP transport
  looks names up through `skiff_psp_net_resolve()` (5 s per try, 2 more tries) and hands curl the
  address (`CURLOPT_RESOLVE`), kept until a request fails. The screen's requests also end after
  60 s in all; downloads have only the stall timeout.
- **Retry policy** (`src/jobs/runner.c`): an error a reconnect cannot fix (a RomM refusal, a full
  Memory Stick, a checksum mismatch) fails the job at once. With the Wi-Fi switch off the runner
  waits for it however long it takes, and that never counts against the job. Any other network
  failure is retried: at once when the attempt received bytes, otherwise after 1, 2, 4, 8 and
  16 s, rejoining first when the network is gone and always after a suspend. Six attempts in a row
  that receive nothing (a failed rejoin counts as one) fail the job; its `.part` file stays, so the
  player's retry resumes. A cancel or a quit stops the transfer within about a second: a cancelled
  job's partial files are deleted, a job interrupted by quitting stays queued.
- Measured on a PSP-1000 (`tests/hardware/resume_probe.c`, 64 MiB over TLS 1.3): the Wi-Fi switch
  was noticed 1.7 s after the last byte and the profile rejoined in 13 s; after a suspend the stop
  hook fired on its first poll, rejoining the profile was enough (8 s, no module reload) and the CPU
  was still at 333 MHz; the HOME menu does not pause a download; keep-awake held off Auto Sleep
  through a 270 s download.
- **A suspend invalidates files left open on the Memory Stick**: writes after waking fail (the
  probe's `result.txt` went silent). Every download attempt opens and closes its own files, and the
  check EBOOTs' report reopens its file when a write fails.
  The download worker can still run between the suspend callback and actual sleep.
  It defers starting jobs while a resume is pending or the queue save reports missing
  media. On an interrupted attempt it releases the transport and waits up to 60
  cancellable 250 ms intervals for resume and a successful size query on the queue
  file. This keeps the remaining batch queued during a temporary storage outage.
- **Clock**: TLS is CPU-bound on a PSP (the CPU is 80–85% busy during an HTTPS download), so the
  network layer runs the CPU at 333 MHz while the network is up and puts the previous clock back
  when it unloads (`skiff_psp_net_load()`, `SKIFF_PSP_NET_CPU_MHZ`). On a PSP-1000 that took HTTPS
  downloads from about 350 to 470 KB/s. The clock has to change before the network modules load:
  with Wi-Fi on, the firmware accepts the call and keeps 222 MHz.

## The app

`include/skiff/app.h` (`src/app/`) is the state machine the player walks through, portable and
tested on the host with a fake platform: STARTING (read `config.ini`, start `skiff.log` at its
`[log] level`, the queue and `installed.json`), SERVER (no address yet: the on-screen keyboard),
CONNECTING (join the Wi-Fi, start TLS, the heartbeat), PAIR, LIBRARY, DETAILS, the downloads
screen and Settings, plus an error or notice screen and a confirmation. The platform reads the
buttons, draws the view the app describes (text already fitted and wrapped), runs the system
dialogs and the network, and reaches it through `skiff_app_env`.

- **Nothing blocks a frame on the network.** Requests to RomM run on the browsing thread (see
  [Threads](#threads-power-and-suspend)) and joining the Wi-Fi (7 to 13 s) is polled, so the
  screen keeps answering: the library scrolls while a page loads, and Back leaves a game whose
  details are still on their way. The browsing thread became affordable once the worker's stack
  shrank from 64 to 32 KB (0.2.0 measured 12 KB used).
- **The Wi-Fi connection** is picked once with the system's network picker and saved as
  `[network] profile`; later launches join it without asking, and a failed join offers the picker
  again. The network stays up until Skiff quits.
- **The library** lists every PSP game; SELECT goes on to the player's favourites (marked in
  RomM's web UI; see [RomM integration](#romm-integration)), then their collections, then every
  game again. The choice is not saved. Switching starts the other list from its first page; a page
  still loading for the list left behind finishes and is dropped rather than cancelled, which would
  cost its connection.
- **Collections** (`src/app/app_collections.c`) list the RomM user's collections and every other
  user's public ones, regular then smart, each with RomM's ROM count (every platform's, as RomM's
  web UI shows it). The list loads each time it is entered. Opening one lists its PSP games in the
  same list as the library (same rows, same dimming, 25 a page), under its name; Back returns to
  the collections at the row it was opened from, and Back on the collections, like SELECT, goes on
  to every game. Listing collections needs `collections.read`: without it in `[auth] scopes`, or
  when RomM answers 403, the screen says to pair again and offers Pair again (the same pairing as
  Settings', which keeps the address, the queue and the installs). A list that cannot load (214
  below, or a lost connection) is said on the screen with Retry, and SELECT still leaves it.
- **A game's details** (`details_view()` in `src/app/app_view.c`) fill the body beside the
  160×220 cover box (288 pixels of text, 224 pixels high under the gap above the first line): the
  name, a heading (size 0.75 against body text's 0.6, on lines of 16 pixels with 4 more under its
  last, so it stands out from the text under it), and the file name (3 lines each at most), the
  facts RomM has (year, genres, players, rating, developer / publisher, regions,
  languages as RomM's two-letter codes, and the size, which every game has) joined with ` | ` and
  packed into at most 3 lines without splitting one (the last is cut with `...`), then the
  download state or the refusal, the save line and the free space, as before. Under a rule comes
  the description, the only part that scrolls: Up and Down move it a line, L and R a window, and
  the fixed part above it keeps the state and the free space in view. An arrow at the window's
  right edge marks more above or below, the text leaving it room, and Scroll (the d-pad's arrows)
  joins the hints only when the description overflows. A game RomM knows nothing about shows only
  its name, file name, size, state and free space, line for line as before 0.6.0. The description
  is wrapped once per game into spans of its text (`skiff_app_wrap_spans()`, at most 128 lines;
  past that the last one shown ends with `...`), so a rebuild of the view (a note, a download's
  progress, a scroll) measures only the fixed part; wrapping breaks at `\n`, which only the
  description carries. Body lines carry a style (`skiff_app_view.line_styles`) that the view sets
  and the renderer draws: the name's lines are wrapped with the measure scaled to the heading's
  size (`SKIFF_APP_HEADING_SCALE`), and the room left for the description is counted in pixels
  (`skiff_app_lines_height()`, which the renderer also steps its lines by), so the window has one
  line fewer than with the name as body text (9 of 13 under a one-line name and the full facts).
- **Startup order**: heartbeat first (205 below RomM 5.3; a newer release line gets a notice once,
  remembered as `[skiff] romm_notice`), then pairing when there is no token, then the `psp`
  platform. The worker starts once RomM answered, with its own copies of the server address, token
  and transport settings, so Settings can change them while it runs.
- **Before a download is queued**: the installer can take the file (one `.iso`, `.cso` or `.zso`,
  a usable name), the queue has room (64 unfinished jobs; the player is told to clear finished
  ones), `installed.json` has room (512 records), and a game already installed asks "Replace your
  installed copy?". `games:` is created first. Downloads already queued count against the 512
  records too, since each will need one.
- **Download all** (START on the favourites or an open collection, `src/app/app_batch.c`) applies
  the same rules to every game of the list; the question names the collection. The browsing thread
  reads the list a page at a time with its games' files (`with_files`, so no request per game), and
  the UI sorts each page as it arrives: installed, changed in RomM (replacing stays a choice made
  game by game), already queued, or not installable are left out and counted; the rest are taken
  in name order while the queue and `installed.json` have room. A game repeated across pages (the
  list changed meanwhile) is taken once. The
  free space is read on the browsing thread and the longest run that fits (with the unfinished
  downloads' sizes and the 8 MiB margin) is kept. After the player confirms, the browsing thread
  plans every target against a copy of `installed.json` (two games with the same safe name get
  distinct targets) and queues them with `skiff_jobs_add_many()`: one save of the queue
  instead of one per game (116 to 233 ms each on a PSP-1000). A game it cannot plan is reported
  with its error, apart from a full queue.
- **Games sent from RomM** (`src/app/app_sends.c`; RomM 5.4 or newer with `DEVICE_INSTALL.ENABLED`
  in its heartbeat, a token with `devices.write` and a `device_id`, and `[downloads] from_romm` not
  `off`): a player picks this PSP in RomM's web UI (**Install on device**) and Skiff adds the game
  to Downloads without asking. RomM keeps each send until the device reports it, and Skiff holds no
  socket (its curl has no WebSockets), so it claims them: right after connecting (after the
  library's first page, before save sync's check), then every
  `SKIFF_APP_INSTALL_CLAIM_INTERVAL_MS` (10 s) while connected, also on Downloads. RomM's dialog
  shows a device online for 90 s after its last claim. A claim runs only when no other call runs
  or waits, the Wi-Fi is joined, and Skiff is not connecting, pairing, in a system dialog,
  "Download all" or a server change; save sync waits for it. A claim that fails on the network
  never joins the Wi-Fi: claims wait for the next join, whoever makes it. Meanwhile the app asks the
  platform at most once a second (`skiff_app_env.net_online`) whether the Wi-Fi was joined again
  since the last suspend, so the download worker's rejoin counts and a PSP left on Downloads
  overnight keeps receiving, also after RomM was out of reach for a while. Only claims try that
  connection: the player's next request still joins afresh until a claim has got through. A round is three calls on the browsing thread, with the sorting on the
  screen's:
  1. `CALL_SENDS_CLAIM`: `remote_install: true` once per connection, the claim (the first 64
     sends; the rest wait for the next one), `skiff_romm_get_rom()` per send and the free space;
  2. sorting, in RomM's order: a game of another platform is refused (219, since RomM sends any
     platform's games but Windows ones to any device), so is one of several files (RomM sends
     update and DLC files with it), then Download all's rules (`app_batch_take()`) on a heap
     batch of the round's own, cut to the free space. A changed installed copy is not replaced
     (replacing stays the player's choice, game by game), and no room in the queue,
     `installed.json` or the Memory Stick is a refusal with its reason;
  3. `CALL_SENDS_QUEUE`: the chosen games queued with one save (`app_batch_queue_run()`);
  4. `CALL_SENDS_REPORT`: every send reported, only after that save: `done` for one queued or
     already in Downloads (RomM's web UI says "Added to downloads"), `already_installed`, or
     `failed` with a reason. Reports have their own call so a slow RomM never holds the queue.

  Skiff keeps no record of sends: one claimed and not reported (Skiff quit, the Wi-Fi went, a
  report failed) comes back on the next claim and finds its game in Downloads or installed, so
  nothing is queued twice; one whose details were lost with the connection is left taken for the
  next claim. A ROM sent twice in one claim is queued once. Reasons are fixed texts or Skiff's
  error sentence with its code, in the PSP's language; never RomM's text, a token or a path, and
  nothing from the claim reaches the Memory Stick. The header says "From RomM: N added to
  Downloads", or "From RomM: N added, M not added (see RomM)", after a round that added or refused
  anything; an empty claim shows nothing and logs no `send` line (only the debug `request:` line
  every request gets). Switched off in Settings, Skiff sends
  `remote_install: false` once per connection (so RomM stops listing the PSP even if an earlier
  run quit before telling it) and never claims. A 403 (218) on registering or claiming stops sends
  until pairing again (one on a report is only logged with its send), a 404
  (the device deleted in RomM, or the feature turned off since the heartbeat) until the next
  connection. While the queue call runs, a download, Download all, a cancel or retry, a server
  change and the confirmations wait; Download all also waits for a claimed round that has not
  queued yet, so its room count never includes slots the round is about to take.
- **Settings**: a new server address clears the token and RomM's device id (they belong to the old
  server) and pairs again. The old server's downloads cannot run against the new one (other ROM
  ids, other files), and neither does what Skiff installed from it say anything about the new
  one (a ROM id and file name may match another game there). So the player confirms, and the
  change goes in an order that never lets either act on the new server: stop the worker, cancel
  the downloads, drop the `installed.json` records (the games stay, protected as copied by hand),
  save `config.ini`, then rebuild the queue and the client. A worker that will not stop in time changes nothing; a failed cancel or
  save keeps the old server and starts a new worker for it. "Pair again" keeps the address and
  the downloads and replaces the token, restarting the worker with it.
- **Saves** (`src/app/app_saves*.c`, RomM 5.4 or newer and a token with the save scopes): once
  per connection, after the library's first page, a check on the browsing thread compares each
  game's saves here and in RomM, then applies every transfer that needs no choice (the saves a
  download replaces are backed up first) while the header says "Checking saves..." and then "Saves: N synced, M need
  you". Conflicts and saves deleted on one side wait for the player: Settings → Saves lists every
  game with its state (Sync, Sync all, Backups), a game's details show its save and offer Sync
  save, and a choice screen shows both sides. Library pages, "Download all" and games sent from
  RomM always go first; save calls wait for them. A token without the save scopes (or one RomM answers 403) shows "Pair
  again", a RomM before 5.4 that save sync needs 5.4 (215); browsing works either way. Pairing
  again or a new server forgets every baseline (backups and saves stay).
- **installed.json is saved off the lock the UI reads**: the worker records a finished download
  under the manifest lock, copies the manifest, and saves the copy without it, so drawing the
  library never waits for the Memory Stick.
- **On the PSP** (`src/platform/psp/app_psp.h`, `app_main.c`): one frame is read the buttons,
  update the app, draw its view, run the system dialog it asks for, present. Five mutexes are
  created at startup: the log's, the queue's two, `installed.json`'s and the network's. The network
  stack is used by one thread at a time, so the UI holds the network lock from the start of a join
  to its end, and while the network picker is open, taking it without waiting (while the worker
  rejoins, up to 30 s, the screen keeps drawing); the worker takes it to rejoin or reload. Each
  request to RomM from the UI holds it too, so the worker never tears the network down under one;
  one made while the worker recovers fails as a lost connection, and Retry joins again. A suspend
  (the power callback's count, `env.suspends()`) is a lost connection too: the app joins again
  before its next request, a call that failed across one is taken as a lost connection whatever
  error it saw (on waking, writes to files opened before fail and the Memory Stick may not be back
  yet: S1.7 saw 302, then 402 from a CA file curl could not read), and a save transfer the player
  started runs once more after the join, once the access point has given an address again (after a
  suspend it can still read as joined: a connection joined before the last suspend is never taken
  as standing). A router can also drop an idle PSP with no suspend, the access point still reading
  as joined (hardware run of December 2026: about 3 minutes idle): a request that fails with a
  network error tells the platform (`env.net_failed`), whose next join drops the connection and
  joins afresh, and the network picker drops it before it opens (it refused with `0x80110405`
  over the stale one). A library page, a game's details or the collections lost that way are
  asked again once after joining afresh (`app_rejoin_and_retry()`), before any error is shown;
  the next one that succeeds allows it again. A restore whose settle failed right after the wake (the Memory Stick not back yet)
  is settled again, `APP_SAVES_SETTLE_ATTEMPTS` times `APP_SAVES_SETTLE_RETRY_MS` apart, before any
  other save call; only then does save sync stop, with Retry on the Saves screen. Quitting
  stops the worker (5 s); only when it stopped are the app, the network (after a disconnect that
  succeeded), TLS and the mutexes released, otherwise the process exit does it. A system dialog
  that will not close ends the app the same way.
- **Secrets**: the token and every custom header value of at least 8 characters are registered
  with the log; a shorter value cannot be found reliably and registering it would withhold every
  line.

## Offline library and launch

`app_start_run` loads and reconciles the bounded manifest and runs save recovery
on the existing caller. Square latches during startup. The UI can also enter Installed
from server setup, connection or pairing before the worker starts. A configured server
with installations gets a 1.2 second grace period before joining. With installations and
WLAN switched off, or `[ui] start_offline = on`, startup goes straight to Installed.
The queue stays on disk and no worker starts offline. Cover lookups use the configured
server identity and the cached path, with no network fallback. Connecting goes back
through the regular network, TLS and authentication code.

`app_launch.c` resolves an installation under the manifest lock. A shelf selection
pins the local path. A remote selection needs a unique matching ID and compatible
platform. Only the logical ISO root with a single image filename, or one folder below
the PS1 root containing `EBOOT.PBP`, can become a target. Paths must resolve and round
trip on Skiff's own device. Legacy records can infer the system from the root. The
existing disc checker reads bounded headers, including the POPS category and PSAR
signature for PBP. These checks detect common damage but cannot prove authenticity,
detect every equal-size substitution or guarantee a playable disc. Use trusted content.

1. Reject saves in progress, unresolved recovery, remote queue edits and other
   critical requests. Explicit pause is required for a live queue. A reversible
   hold under the queue lock prevents new starts. Active stored transfers can
   checkpoint, while unpack and conversion must finish. Completion publishes the
   installation before the queue state. The caller waits on the commit lock, checks
   write failures and validates the file. Back, suspend or timeout cancels preparation.
2. On success the main thread copies the target, stops the worker and caller, destroys
   the app, disconnects, releases TLS and stops graphics. Incomplete teardown blocks
   execution. Reopen storage, validate again and sync the device. Check HOME and the
   suspend counter immediately before LoadExec.
3. [ARK parameters and source references](launch-lab.md#execution-contracts-and-limits)
   live behind `launch_psp.c`. The probe checks exports, independently of the entropy
   provider. No fallback weakens TLS. A returned call is an error. When teardown was
   complete START recreates Skiff offline. Otherwise HOME lets the process exit.

Successful LoadExec replaces Skiff. Quit normally goes to the XMB. An ARK launcher or
plugin can change global exit behaviour. Skiff installs neither and writes no ARK
configuration. A future emulator adapter would need a trusted local executable and
an explicit per-emulator argument contract. Retro records currently expose only their
location. There is no filesystem discovery or play history.

### Saving interactive preferences

View, artwork prefetch, dynamic colour, reduced motion and offline startup
update the validated in-memory configuration immediately. `CALL_PREFERENCES`
takes a private snapshot using the browsing caller's otherwise unused page
buffer. New edits made during a write coalesce into the next snapshot. An
unrelated screen change cannot cancel this call. The same crash-safe replace
and device sync sequence runs on the caller. A failed write leaves the current
session's choice visible and shows a localised warning. The next edit includes
all current choices.

Play waits for the user to retry while a save is outstanding. Account, network
and server changes retain their synchronous commit rules. On HOME, only after
both threads have joined, shutdown persists any queued edit the caller could
not take. No new thread or persistent configuration buffer is needed.

## UI: GU + intraFont

The UI draws with the PSP's GU directly and renders text with intraFont, rather than SDL2:

- Skiff needs the system dialogs, the network picker (`sceUtilityNetconf`) and the on-screen
  keyboard (`sceUtilityOsk`), which must run inside a GU render loop. Mixing them with SDL2's
  renderer is fragile.
- intraFont draws with the fonts in the PSP firmware, so nothing is bundled. Skiff loads only the
  Latin font (`ltn0.pgf`), which covers the accented letters English and Spanish need; a character
  it lacks is drawn as a placeholder. Text from RomM's metadata has its typographic punctuation
  (curly quotes, dashes, the ellipsis) made ASCII when it is parsed (see
  [RomM integration](#romm-integration)): `ltn0.pgf`'s coverage past Latin-1 was not checked on
  hardware, and ASCII is certain.
- With intraFont 4.1 in medium cache mode, the Latin font starts with an empty
  256 × 256 texture. The PSP renderer uses four bits per texel (T4). Skiff
  replaces the library allocation with a 32 KiB buffer aligned to a 64-byte
  cache line, clears it and writes back and invalidates the range once.
  The font writes newly decoded pixels through the uncached address so the
  graphics chip can read them during the same print. Unload restores the
  heap address before intraFont frees it. Recheck the texture format, cache
  initialization and ownership when upgrading intraFont.
- Japanese is not supported at first: intraFont loads a font file whole into the heap, and the
  Japanese one costs megabytes on a 32 MB PSP. If players ask for it, `jpn0.pgf` becomes the Latin
  font's fallback (`intraFontSetAltFont()`), loaded only when a string needs it. Text is UTF-8
  throughout, so that change stays inside `ui/`.
- `libintrafont` is packaged by pspdev. Its licence (CC BY-SA 3.0) ships with the release's
  third-party licences (`scripts/psp-packages.txt`).

Phase 1 confirmed this with a prototype on hardware (`tests/prototype/ui_proto.c`, see
[Testing](testing.md#ui-prototype)). The prototype still draws a Japanese line and measures both
fonts, so the cost of adding Japanese later is known.

The UI is split along the platform line:

- `include/skiff/ui.h` (`src/ui/`, host-tested) holds what is not drawing. Buttons become actions:
  confirm and back follow the console's own setting, so Circle confirms on Japanese consoles and
  Cross elsewhere. A held d-pad direction or shoulder button repeats after 20 frames, then every 4.
  It also holds a scrolling list (up and down wrap, L and R page and stop at the ends), and text cut
  to a width between UTF-8 characters with `...`, since the Latin firmware font has no `…`. The
  face buttons' symbols and the d-pad's up and down arrows (the Scroll hint, and the marks of a
  scrolling text) are pixel patterns tested here and drawn one sprite a pixel.
  Measuring text costs time on the PSP, so labels are cut once, when they change, not every frame.
  The rest is download progress (percent, a rate smoothed over 2-second windows, time left) and
  sizes and durations as the player reads them (`1,5 GB` in Spanish, `2 h 05 min`).
- `src/platform/psp/ui_psp.h` draws those models with GU and intraFont: a header and a footer of
  button hints with the PlayStation symbols, a list with its highlight and scroll bar, a progress
  bar, and the dim backdrop under a system dialog. It disables the depth test before every
  rectangle and writes vertices back from the data cache (AGENTS.md). The UI prototype is drawn by
  it, so the headless run in CI exercises the renderer.
- `src/platform/psp/dialog_psp.h` runs the on-screen keyboard and the network picker one step per
  frame: the caller draws its screen and the backdrop, then the dialog's update lets the system draw
  over them. It keeps what the prototype learnt on hardware: a refused close is asked again every
  frame, and a dialog still there 10 s after being asked to close is given up on (it may own the
  screen and buttons, so the app ends there); the network modules stay loaded under an open or
  stuck picker. The keyboard works in UTF-16; `skiff/ui.h` converts to and from UTF-8, with invalid
  input replaced by U+FFFD, so the conversion is host-tested and checked by the self-test on
  the PSP's signed `char`. The UI prototype runs its dialogs through this module.

## Errors and languages

`include/skiff/error.h` holds one X-macro table that generates the `skiff_err` enum, the stable
names and the English messages. Codes are grouped by layer (1xx network, 2xx RomM, 3xx storage,
4xx config) and never renumbered, because players quote them in bug reports. The
[troubleshooting guide](../guide/troubleshooting.md) documents every code, and a pre-commit check
(`scripts/check-error-docs.sh`) fails if a code is missing from it.

What the player reads comes from `include/skiff/i18n.h` (`src/i18n/`), in English or Spanish:
Spanish when the PSP's system language is Spanish, English otherwise. Both languages live in
tables a missing string cannot get past:

- UI strings are one X-macro table with the English and Spanish text side by side, so a row
  without its translation does not compile. The unit test checks each row: both texts use exactly
  the placeholders the row declares, and only characters the Latin firmware font draws (ASCII and
  Latin-1).
- English error sentences are `error.h`'s messages, so there is one source. Spanish ones are a
  table naming each `error.h` code once: a misspelt code, or a code added to `error.h` without a
  Spanish row, does not compile.
- Placeholders are `{1}` to `{9}`, positional so a translation can reorder them, and filled only
  with strings. A translation therefore cannot introduce a printf conversion that does not match
  its argument. Numbers are formatted first, with the language's decimal separator.

An error is shown as its sentence followed by its code, e.g. "Could not reach the RomM server
[102]", which players quote in bug reports. Logs always use the stable name and number, never
translated text.

## Configuration

`config/` reads and writes `PSP/GAME/Skiff/config.ini` (`include/skiff/config.h`). The player may
edit it on a computer, and Skiff writes it too (pairing saves the token, Settings the address), so
there is one file and Skiff changes only the line of the key it sets: comments, keys it does not
know and the player's order survive.

| Section | Key | Rule |
|---|---|---|
| `[skiff]` | `version` | Schema version; absent means 1, a newer one is refused (402) |
| `[server]` | `url` | Explicit `http://` or `https://`, no blanks (the transport's own rule) |
| `[server]` | `ca_file` | A file name in the Skiff folder; empty for the bundled Mozilla CAs (`cacert.pem`), which a set one replaces |
| `[auth]` | `token` | Printable ASCII without blanks |
| `[auth]` | `device_identifier`, `device_id`, `scopes` | Printable ASCII without blanks; written by pairing (below), `scopes` as what RomM granted, comma-separated |
| `[mtls]` | `cert_file`, `key_file` | File names in the Skiff folder; one without the other is 401 |
| `[headers]` | any name | Sent on every request; not `Authorization`, `Host`, `Range` or `If-Range` |
| `[log]` | `level` | `error`, `warn`, `info` or `debug` for `skiff.log`; `info` when unset |
| `[network]` | `profile` | The Network Settings connection (1-10) Skiff joins; Skiff saves the one picked in the network picker on the first launch |
| `[skiff]` | `romm_notice` | The newer RomM release line the player was already told about; written by Skiff |
| `[downloads]` | `from_romm` | `on` or `off` (any case): whether games sent to this PSP from RomM's web UI (Install on device) are added; on when unset or empty. Settings' **Games from RomM** row writes it |

- **Parsing**: a UTF-8 byte-order mark and CRLF line endings are accepted (Notepad writes both);
  names ignore case; `#` or `;` starts a comment only at the start of a line, because a token or a
  proxy secret may contain `#`. An empty value means the setting is not set.
- **Refusals name the setting**: every error carries the line, section and key, so the player is
  told which one to fix (400 damaged line, 401 missing key, 402 bad value). A value that does not
  fit is refused, never cut; a setting given twice is refused rather than one silently winning.
  Unknown keys are ignored, so an older Skiff reads a newer file, and the first one is kept for a
  log warning, since a typo such as `ca-file` would otherwise do nothing.
- **Saving**: `config.ini` is replaced whole with the storage seam's crash-safe replacement (see
  [Small files replaced whole](#downloads-and-storage)), and an edit is parsed before it is saved,
  so a saved file always loads.
- **Schema changes**: the `version` key exists from the first release; migrations arrive with the
  first change to the schema.

## Logging

`log/` (`include/skiff/log.h`) writes `PSP/GAME/Skiff/skiff.log`, the file the bug report form
asks for. A logger is an object the app creates and passes to the layers that log (`jobs/`,
`app/`), not a global; `net/` and `romm/` return errors and leave logging to their callers. Lines
read `2026-10-06 12:34:56.789Z W jobs: text`: the time comes from a clock the platform supplies
(the real-time clock on the PSP, since `time()` has no date there), the level is one of error,
warn, info and debug, and errors appear by stable name and number, never translated.

- **Batched writes**: lines wait in an 8 KB buffer, because every Memory Stick write during a
  download also pauses Wi-Fi reception ([Download speed](hardware-findings.md#download-speed)). A
  batch is written when the buffer is full, after every warning or error (so they survive a crash),
  when the logger is destroyed, and when `jobs/` asks for it right after the download engine's own
  1 MiB write, while reception is paused anyway. Before publishing a result the browsing
  thread also writes a batch if the buffer is at least three quarters full. This leaves room
  for UI diagnostics without making a write for every cover. A failed batch still follows
  the normal retry policy.
- **Suspend-safe and durable**: each batch opens the file, writes, syncs and closes it, so no
  handle is left open for a suspend to invalidate and a crash cannot lose a warning already
  written. A batch that fails is tried once more at the same offset (a handle lost
  to a suspend works again once reopened). One refused twice stays in the buffer and goes out with
  the next warning, error or flush, written over whatever part of it reached the file: right after
  a suspend the Memory Stick can refuse for longer than one retry, and the line logged then (why
  the download stopped) is the one a bug report needs. While the Memory Stick keeps refusing, a
  full buffer gives up its oldest lines rather than retry per line, and the batch that finally
  goes out starts with a line saying how many were lost. A part of a batch whose first lines were
  given up meanwhile cannot be written over; it stays (the storage seam cannot shorten a file) and
  is cut off from the next batch by a line break. Logging never fails its caller.
- **Size cap**: past 256 KB the log moves to `skiff.log.1`, replacing an older one, and a new file
  starts. If the move fails, the log starts over rather than grow past the cap.
- **Redaction in the logger, not at call sites**: the values that are secret (the token, the
  custom header values) are registered once with `skiff_log_add_secret()` and replaced by
  `[redacted]` wherever they appear in any line, also in a URL or a response logged by mistake
  (values nested in or overlapping one another are redacted as one stretch). Registration fails
  closed: a value the logger cannot hold (under 8 or over 255 bytes, or past 12 values) makes every
  later message show as withheld; `config.ini`'s checks keep configured values inside those
  limits. A
  line cut at its maximum length also loses any tail that could be the start of a secret.
  `skiff_log_header()` shows the value only of headers known to carry none (`Content-Length`,
  `Content-Range`, `Content-Type`, `ETag`), so an unknown proxy header is hidden by default.
  Control characters are replaced, so text from a server cannot forge log lines.

## RomM integration

| Need | RomM API |
|---|---|
| Version check | `GET /api/heartbeat` |
| Pairing | Device-code flow: `POST /api/auth/device/init` (`client_device_identifier`, `name`, `client`, `platform`, `client_version`, `requested_scopes`) gives a `device_code` and a `user_code`; the user approves in the web UI while the PSP polls `POST /api/auth/device/token` for an `access_token` and its `device_id` |
| Fallback auth | Client API token (`rmm_…`) as `Authorization: Bearer` |
| Browse | `GET /api/platforms`, then `GET /api/roms?platform_ids=…&limit=…&offset=…`, **paginated** so one JSON page stays small; a ROM's files, cover, description and facts from `GET /api/roms/{id}` |
| Favourites | The same list with `favorite=true` (and `with_files=true` when each ROM's file is needed) |
| Collections | `GET /api/collections` and `GET /api/collections/smart` (`collections.read`); a collection's games are the same list with `collection_id=` or `smart_collection_id=` |
| Download | `GET /api/roms/{id}/content/{file_name}` with `Range` and `If-Range`; with `?format=iso`, `cso` or `zso` (RomM 5.4 with download conversion on: the heartbeat's `CONVERTO.ENABLED`, a ROM's `download_formats`), RomM converts the file first, answering 202 with `Retry-After` while it does and 406 when it cannot |
| Cover | The ROM's `path_cover_small`, a file RomM's web server serves under `/assets/romm/resources/`, without a token |
| Saves | The PSP ROMs with saves (the ROM list with `has_saves=true`), `POST /api/sync/negotiate`, `POST /api/saves` (multipart), `GET /api/saves/{id}` (its device), `GET /api/saves/{id}/content`, `POST /api/saves/{id}/downloaded`, `POST /api/sync/sessions/{id}/complete`, each tagged with this PSP's `device_id` (RomM 5.4) |
| Sends | Games a player sends to this PSP from RomM's web UI (Install on device, RomM 5.4 while the heartbeat's `DEVICE_INSTALL.ENABLED` is true): `PUT /api/devices/{device_id}` with `{"capabilities":{"remote_install":true}}` (or `false`), `POST /api/devices/{device_id}/installs/claim`, `GET /api/roms/{id}` per send, and `PUT /api/devices/{device_id}/installs/{request_id}` with `done`, `already_installed` or `failed` and a reason (`devices.write`, a token bound to this device) |

Custom headers: `config.ini` may define extra HTTP headers sent on every request. This covers
proxy access schemes the PSP cannot otherwise satisfy — notably Cloudflare Access service tokens
(`CF-Access-Client-Id` / `CF-Access-Client-Secret`) — without a VPN or a client certificate. It is
a few lines in the transport and a cheaper alternative to mTLS for users already behind such a
proxy. Header values are secrets: redacted in logs, same caveats as the token.

Version policy (`skiff_romm_check_version()`): below 5.3, the release that brought device-code
pairing and per-file hashes, Skiff refuses to run (`SKIFF_ERR_ROMM_UNSUPPORTED_VERSION`, 205). A
newer release line than the one tested (5.4) is allowed with a one-time notice, because refusing
every untested release would break Skiff with each RomM update; a patch release gets no notice. A
version that does not start with a number (a development build) is allowed with the notice too.

The client (`include/skiff/romm.h`) reads each response into a buffer of at most 512 KiB and parses
it with cJSON 1.7.16 (pspdev's package; the host image builds the same version). A larger response
is refused (204), never cut, and so is anything that is not RomM's JSON: a proxy's login page, a cut
body, valid JSON followed by anything but blanks, a missing field, a number that is not a whole,
non-negative value below 2^53, a control byte or an escaped NUL inside a string, or a string other
than a name (a slug, a CRC, the server version) longer than its field or holding a control
character. A name (a ROM's title or file name, or a file's name) with an escaped control character,
or too long for its field, does not refuse its page: the item is listed with each control character
(C0, DEL or C1) shown as `?` and a long name cut at a UTF-8 character boundary and ended with `~`,
but it is not downloadable (a ROM's files neither), since that is not the name RomM serves the file
under. Before cJSON builds its tree, a scan counts the values the body holds (at most 32768, about
44 bytes each on the PSP): RomM's responses run near one value per 20 bytes, while a body of tiny
values would otherwise cost megabytes. A request peaks near 2 MB. ROM lists ask for 25 ROMs a page,
ordered by name: an unidentified ROM is about 2.6 KB of JSON and one with metadata several times
that, so a page stays well under the cap (cJSON's tree and its strings stay within the budget above)
and fills a screen in one request. They also turn off `with_char_index`, `with_filter_values` and
`with_rom_id_index`: RomM includes those by default, and they grow with the whole library, not the
page. They turn off `with_provider_metadata` too (RomM 5.5+, ignored before): each ROM's raw
metadata from every provider, which Skiff never reads. RetroAchievements' achievement lists alone
made a page of 25 PS1 or NES games 650 to 815 KB on RomM 5.5.2, against about 100 KB without
(December 2026). A page that is not the one asked for (another offset, more ROMs than the limit or than the
total leaves, a ROM of another platform) is refused, as are a ROM's details returned under another
id or listing a file of another ROM. List items carry the ROM's name, file name, size and CRC-32;
`files[]` comes with `GET /api/roms/{id}`, and with a list only when it asks `with_files` (about 0.5
KB more per ROM). A ROM listed with exactly one file that reads as its own carries that file
(`skiff_romm_rom_summary.file`), so a download needs no request for its details; anything else
(several files, a file of another ROM, a broken entry) leaves the ROM listed without it, rather
than refusing the page.

Favourites are the same list with `favorite=true`: RomM keeps a player's favourites as their own
collections marked `is_favorite` (a user may have several, which RomM merges), created by its web UI
on the first favourite, and the filter needs no scope beyond `roms.read`, so Skiff's token reads
them. A player without favourites gets an empty list. RomM's collection endpoints need
`collections.read`, which pairing asks for as an optional scope the player may decline (see
[Pairing](#pairing)). RomM records CRC32, MD5 and SHA-1 for every file, so the
integrity check can use any of them; its `crc_hash` is hexadecimal, read with or without leading
zeros.

Collections (`skiff_romm_list_collections()`) come from RomM's two lists, regular and smart, read
one after the other and kept in that order (each is in RomM's name order). Neither is paged: each
holds the user's own collections and every other user's public ones, each with every ROM id it
holds and, for a regular one, a small and a large cover path per ROM (about 150 bytes a ROM; a
smart one keeps 5 covers). Skiff reads only the id, the name (in display form, as a ROM's), the
kind and RomM's `rom_count`, skips favourites collections (the favourites list holds their games)
and asks for no virtual ones (RomM generates hundreds, one per genre, company and so on). Each
answer must fit the same caps as any other (512 KiB, 32768 values), which holds about 3,300 covered
ROMs across all the visible regular collections; at most 128 collections are kept. Past any of
these the list is refused whole with its own error (214, "too many collections, or too large
ones"), never shown in part: RomM offers no smaller request that still names the collections (its
`/identifiers` calls give ids only, and one request per collection would cost 0.3 s each on a PSP
and still fail on one large collection). A collection's games are the ROM list with
`collection_id` or `smart_collection_id` (1 or more, which RomM requires), paged and checked as any
other list; that needs only `roms.read`, and since RomM 5.4 another user's private collection
lists nothing.

Download URLs percent-encode every byte of the file name except letters, digits and `-._~`: a `#`
would otherwise end the path, a `?` start a query, a `/` split it. The URL builder takes the file
RomM listed and refuses one whose name was not usable. The heartbeat is public and is
sent without the token.

A ROM's details name its small cover (`path_cover_small`, `skiff_romm_rom.cover_path`): not an API
endpoint but a path on the server, such as
`/assets/romm/resources/roms/1/2/cover/small.png?ts=2026-10-09 23:02:27`. RomM's nginx serves those
files to anyone, so a cover request carries the custom headers but not the token, and the `ts`
query (when RomM last changed the ROM) marks the file as never changing. That query holds a raw
space, so `skiff_romm_cover_url()` percent-encodes every byte other than letters, digits and
`-._~/?=&:`. A path outside `/assets/romm/resources/`, or with a `.` or `..` segment, a backslash or
a control character, is treated as no cover, so a response cannot send Skiff elsewhere; a cover never
refuses its ROM. RomM makes the small cover by resizing the stored one to 40% (20% from 1000 px
tall) and saving it under the stored file's extension: a PNG for every metadata provider, the
upload's format for artwork uploaded in the web UI. Its WebP option writes a copy beside each cover
without changing these paths.

A ROM's details also carry what the details screen shows about the game
(`skiff_romm_rom.metadata`, `src/romm/metadata.c`): its description (`summary`), the year, genres,
player count, developer, publisher and rating of `metadatum` (the merge RomM makes of its metadata
providers), and the `regions` and `languages` it read from the file name's tags or a provider. All
of it is decoration, so the rule is the opposite of the rest of the response: nothing refuses the
ROM. A field that is absent, null, of another type, out of range, too long for its buffer or holding
a control character is left out, and so is such an entry of a list (the rest is still read). Only
the description is kept in part: it is prose, shown and never used in a path, a request or the log,
so its control characters are dropped (line breaks kept as paragraphs, at most one empty line in a
row; tabs and carriage returns become spaces) and a long one is cut at a UTF-8 character boundary
at 2 KiB with `...` (about 45 lines beside the cover; the ROM structure is held twice, as the
details shown and as the request's result, on a 32 MB PSP-1000). Names are cut differently (with
`~`, and made undownloadable) because a name is also a file's identity; a description is not.
Typographic quotes, dashes, the ellipsis, primes, the bullet and the special spaces become their
ASCII forms, and soft hyphens and zero-width characters are dropped, since they are past the
Latin-1 that the PSP's Latin firmware font holds. The units are RomM 5.4.0's
(`backend/utils/roms_columns.py`, `backend/endpoints/responses/rom.py`): `first_release_date` is
Unix milliseconds (every provider's date is scaled to them; `0` means none), shown as its UTC year;
`average_rating` is the mean of the providers' scores each scaled to 0-100, shown rounded out of
100; `player_count` is a string RomM sets to `"1"` both for single-player games and for every game
it knows nothing about, so `"1"` is not shown. Genres keep RomM's order (it sorts them, so the first
two are alphabetical); without developers or publishers (scans before RomM split them), the first
company is taken as the developer. The self-test parses a description with typographic punctuation
and a C1 control character on the PSP's signed `char`, and a release date past 32 bits of
milliseconds in 2100 (not a leap year).

The save sync calls (`include/skiff/romm_saves.h`, RomM 5.4 or newer, a token with the
`assets.*` and `devices.*` scopes) carry this PSP's `device_id` on every call, since RomM does not
take it from the token on `/api/saves`. Negotiate lists the ROMs Skiff knows and the saves it holds,
and never sends RomM's `emulators` filter: without it the saves of every emulator in a slot meet, so
a PPSSPP save in `autosave` pairs with this PSP's, but the operations cover every slot of the ROMs
listed and the caller keeps its own. RomM's `action` is advice: the saves layer decides from its own
baseline and the hashes. An upload streams the file from the Memory Stick between a multipart head
and tail Skiff writes itself (16 KB reads, exact `Content-Length`, boundary `skiff-<content
hash>`), so a save never sits whole in memory; `overwrite=false` gets RomM's guard, its 409 meaning
the slot holds a version this PSP has not synced (212), and RomM's 413, or a proxy's, is 213. A
download writes `<path>.part` and renames it once whole, never past the caller's byte cap, with
`optimistic=false`, so RomM records what this PSP holds only when `downloaded` confirms it.
Upload answers, negotiate plans and their strings are bounded and checked like every response; a
device name is only shown, so it is kept in display form.

The install calls (`include/skiff/romm_installs.h`) serve games sent from RomM's web UI. RomM keeps
each send as an install request, only in Redis, until the device reports it; one not reported
expires `DEVICE_INSTALL_REQUEST_TTL_DAYS` (2 by default) after its last change. RomM checks nothing
about the platform (only that it is not one of `DEVICE_INSTALL_EXCLUDED_PLATFORM_SLUGS`, Windows
by default), so the app refuses a game of a platform it has no installer for, and picks the
installer of the game's own platform for the others (PSP and PS1 games).

- **Register**: `PUT /api/devices/{device_id}` with `{"remote_install": <on>}` as the whole
  capabilities: RomM replaces the dict, keeps it while Skiff is not running, and lists a device in
  Install on device only while it is true. Skiff sets no other capability. The answer must be this
  device holding that value.
- **Claim**: `POST …/installs/claim`, no body. RomM takes every pending request and returns every
  one this device holds taken, oldest first, again on every claim until it is reported, so a claim
  not acted on loses nothing. Skiff keeps the first 64 (`total` and `dropped` are counted for the
  log). A request id is put in a URL only in the shape RomM makes it (a UUID4): 36 lowercase
  hexadecimal digits and hyphens, the hyphens after the 8th, 12th, 16th and 20th digit (the UUID's
  version and variant are not checked); any other is dropped, never reported, and expires in RomM. A
  status other than `taken`, another device's request or a wrong type refuses the whole claim
  (204). `file_ids` is only counted (at most 64 read).
- **Report**: `PUT …/installs/{request_id}` with `{"status":"done|already_installed|failed"}` and,
  for a refusal, `"reason"`: cut to at most 500 bytes on a UTF-8 boundary (RomM takes 500
  characters); a control character refuses it. The answer must be that request with that status.
- **Statuses**: 403 on any of them is 218 (the token may not receive games, or is not bound to this
  device: a pasted API token); 404 is 202 (the device deleted in RomM, the feature turned off, or
  for a report a request already ended or cancelled in the web UI); a report's 409 (still pending)
  is 202 too; a claim's 409 (RomM's requests kept changing under it) is 203, tried again later.
- **Heartbeat**: `skiff_romm_server.installs_enabled` is 1 only for `DEVICE_INSTALL.ENABLED: true`;
  RomM 5.3 has no such key, which never fails the heartbeat.
- The transport gained `PUT` for these: curl sends it as a POST body under
  `CURLOPT_CUSTOMREQUEST`, set or cleared on every request so a reused handle never keeps the verb.
  The layer logs nothing; the token travels only in the `Authorization` header.

### Pairing

`include/skiff/romm_pairing.h` runs RomM's device-code flow, which follows RFC 8628 (the OAuth
device grant):

1. `POST /api/auth/device/init` (open, rate-limited) with this PSP's `client_device_identifier`,
   `name` "Skiff on PSP", `client` "skiff", `platform` "psp", `client_version` and the scopes Skiff
   asks for. `platforms.read` and `roms.read` are all that browsing and downloading need (checked
   against RomM 5.3.1), favourites included, and are required. The rest are optional: save sync
   (Phase 4) needs `assets.read` and `assets.write` (the player's own saves) and `devices.read`
   and `devices.write` (RomM's record of what this PSP synced), and collections need
   `collections.read`. `devices.write` also lets the PSP receive games sent from RomM's web UI
   (registering `remote_install`, claiming and reporting sends), which needs no other optional
   scope. None of them changes the library. RomM answers
   201 with a `device_code`, an 8-character `user_code` (letters and digits, e.g. `7EGGP3VE`), a
   `verification_path` relative to the server (`/pair/device`, also with `?user_code=`), `expires_in`
   (600 s) and `interval` (5 s). Skiff shows the code and the server's address plus the path with
   `?user_code=` (RomM 5.3.1's page reads the code only from the address, it has no field for it),
   broken before the `?` when it does not fit a line so the code stays whole, and the same address
   as a QR code beside it (`skiff_ui_qr_encode()` in `include/skiff/ui.h`, Nayuki's QR Code
   generator, level M, at most version 10; an address too long for that is shown as text only). A
   path that is not on the server (a full URL, `//host`) is refused, so a response cannot send the
   player to another site.
2. The player approves on that page in RomM's web UI, where they may grant fewer scopes.
3. Skiff polls `POST /api/auth/device/token` with the `device_code` every `interval`. RomM answers
   400 with `{"detail": ...}` until then: `authorization_pending`; `slow_down` when polled too soon,
   which adds 5 s to the interval for good (a 429 counts the same); `access_denied` when refused
   (207); `expired_token` when the code ran out or was already used (208). Once approved it
   answers 200 with `access_token`, the `device_id` RomM gave this PSP and the `scopes` granted. A
   token without `platforms.read` and `roms.read` could neither browse nor download, so it is not
   kept (209). A token without an optional scope is kept: RomM's page lets the player untick
   save sync and collections and keep a token that only reads, and those features then ask to
   pair again. A token granted a scope Skiff did not ask for is not kept (204): it would sit on a
   removable Memory Stick able to do more than Skiff needs.
4. Skiff writes `token`, `device_id`, `scopes` (what RomM granted, comma-separated in the order
   Skiff asks) and `device_identifier` into `config.ini`'s `[auth]` section with the same
   line-preserving edit as Settings, then saves it crash-safely. A token without `scopes` (pasted
   by hand, or paired by an older Skiff) counts as one that only browses and downloads. A server
   change clears `token`, `device_id` and `scopes`.

The `device_identifier` is 16 random bytes in hexadecimal, made once (on the PSP from KIRK, the TLS
randomness source) and kept, so RomM sees the same device each time this PSP pairs. The
`device_code` is a credential until it expires and the token is one for good: neither is logged,
and every copy of them (the raw response, cJSON's tree, also when it is refused for junk after the
JSON, the request body) is wiped before its memory is freed. The one copy out of reach is what
cJSON frees itself when a body is not JSON at all. Neither request sends a token: both endpoints are open.

## Downloads and storage

`include/skiff/download.h` runs one download attempt; the caller (`jobs/`) decides whether to try
again (`skiff_download_retryable()`: Wi-Fi, name lookup, connect, timeout, lost connection) once the
network is back.

- **Atomic**: download to `<target>.part`, then rename into place. A pulled Memory Stick or a
  power-off never leaves a half-written file under the final name.
- **Progress**: `<target>.resume` records how many bytes of the `.part` file are on the device, the
  CRC-32 of exactly those bytes, the ETag and the file's expected size and CRC-32. Every 4 MiB
  (`SKIFF_DOWNLOAD_CHECKPOINT_BYTES`, about 9 s at 470 kB/s) Skiff writes and syncs
  the buffered bytes. Mid-transfer it closes and reopens the partial file at that offset
  before publishing the next checkpoint. If a size query fails with an I/O error when
  resuming, Skiff preserves both files for a retry. An attempt that fails for any reason but the Memory Stick saves its
  exact offset before returning. FAT has no atomic replace, so the file ends with a CRC-32 of its
  own lines: one cut short by a power loss is refused and the download starts over. A `.resume` file
  for another size or CRC-32, or a `.part` file shorter than its offset, also means starting over.
- **Resume**: `Range` from the saved offset plus `If-Range` with the saved ETag, so a file that
  changed on the server comes back whole (200) and restarts instead of being stitched from two
  versions. Only a strong ETag is kept: a weak one (`W/`) cannot be used with `If-Range`, so such a
  download always restarts. A server that ignores ranges also answers 200, with the same result.
- **Checks before writing**: the status and headers are judged before the first byte touches the
  Memory Stick. Only a 200 with the expected size, or a 206 starting at the saved offset of a file of
  the expected size, is written; an error page (a proxy's login page, a 401) leaves the `.part` and
  `.resume` files as they were. A 416 means the server no longer has what was being resumed: the
  progress is dropped.
- **Integrity**: the CRC-32 RomM records for the file is computed while downloading (zlib, 33 MB/s
  on a PSP-1000), continued from the saved value on resume, so resuming never re-reads the `.part`
  file. A finished file that does not match is deleted with its progress (206): the usual cause is a
  file replaced on the server without a rescan, so RomM's checksum is stale.
- **Files RomM converts** (`?format=`, RomM 5.4): RomM records neither size nor CRC-32 for the
  converted file, so the spec gives none (`expected_size` 0). The size comes from the 200's
  `Content-Length` (refused without one), the free space is checked again once it is known, and
  the `.resume` file keeps it for a resume, whose 206 must give the same total. Instead of a
  CRC-32 the finished file's structure is checked before the rename (`skiff_download_spec.check`,
  `include/skiff/disc_image.h`): an ISO's primary volume descriptor at sector 16, a CSO's or
  ZSO's header and index within the file. A file that fails is deleted with its progress (223).
  RomM refreshes a converted copy's modification time on every request, and nginx builds its ETag
  from it, so a resume a second later gets the whole file again (200): safe, only slow.
- **The log rides on the writes**: the engine calls `after_write` right after each block reaches
  the Memory Stick, and the runner flushes the log then, while Wi-Fi reception is paused anyway.
- **Throughput**: writes go to the Memory Stick in 1 MiB blocks
  (`SKIFF_DOWNLOAD_WRITE_BUFFER_BYTES`), on the download's own thread. While the Memory Stick
  writes, Wi-Fi data stops arriving, and each pause costs about 0.1 s before the transfer is back
  to speed, so fewer, larger writes are faster. On a PSP-1000 at 333 MHz a 64 MiB download ran at
  296 KB/s with 128 KB writes, 386 KB/s with 1 MiB writes, and 310 KB/s with 128 KB writes on a
  separate writer thread: the Memory Stick blocks reception whichever thread writes, so a writer
  thread is not worth its complexity. The network alone delivered about 480 KB/s
  (`tests/hardware/resume_probe.c`, `scenarios=speed`).
- **Storage seam**: the download writes through `include/skiff/storage.h`, not the C library. On the
  PSP newlib's `off_t` is 32 bits, so stdio cannot place a file position past 2 GiB; the PSP
  implementation uses `sceIo` with 64-bit offsets. A rename never replaces a file (FAT cannot do it
  in one step): the target is removed first. For save sync the seam also lists a folder
  (`skiff_storage_list()`, one level, names over 127 bytes skipped and counted, never cut), reports
  a file's size and date (`skiff_storage_stat()`) and removes an empty folder
  (`skiff_storage_rmdir()`, which lists the folder first: PPSSPP's `sceIoRmdir` removes a full
  one). On the PSP a date is the console's local time as FAT records it, with no time zone: it is
  compared only with dates from the same Memory Stick. Names are compared without case (PPSSPP
  lists `folder` as `FOLDER`).
- **Limits**: every download attempt checks free space before its request
  (`skiff_storage_check_room()`): what is still to come plus 8 MiB
  (`SKIFF_STORAGE_FREE_MARGIN_BYTES`) for the `.resume` file, the log, `config.ini` and the file
  system's own entries, so a download never fills the Memory Stick to the last byte. The target's
  folder must exist (`skiff_storage_mkdirs()`), or the attempt fails with 303 before any request. A
  device that cannot report its free space is not refused: a full one still fails the write with
  301. A file
  of 4 GiB or more is refused whatever the space (FAT32, 304). On the PSP free space comes from the
  device's cluster counts (`sceIoDevctl`, `SCE_PR_GETDEV`).
- **Names**: a file name from RomM passes through `skiff_storage_safe_name()` before it becomes part
  of a path (`include/skiff/storage_paths.h`). Characters FAT refuses (`\ / : * ? " < > |`), control
  characters and bytes that are not UTF-8 become `_`, so a name can never add a folder or a device;
  blanks at the start and blanks and dots at the end go (FAT drops trailing dots); a DOS device name
  (`CON`, `NUL`, `COM1`…) gets a leading `_`; a name over 127 bytes is shortened between characters,
  keeping its extension. A name that cleans to nothing (`..`) is refused.
- **The download queue** (`PSP/GAME/Skiff/queue.json`, `include/skiff/jobs.h`): each job is a
  ROM id, its file's name in RomM, the format to ask RomM for (none for the stored file), the
  target path the installer chose, the size and CRC-32 of RomM's file, a state (queued, active,
  done, failed, cancelled), the last error and the attempt count. Version 2 of the file added the
  format: an older Skiff refuses the file rather than download a stored CHD under a `.cso` name;
  version 1 files load as stored downloads. It is
  saved on every state change, replaced whole (below). The URL is built when the job runs, so a new
  server address or token applies to jobs already queued. A job left active by a quit or a crash
  is queued again on the next launch and resumes from its `.part` file; a damaged queue file is not
  used (the queue starts empty, and the log says so), and an unusable job in it is dropped alone.
  The same file of the same ROM is never queued twice. At most 64 jobs: finished ones make room.
  While RomM converts a job's file it answers 202: the runner asks again after `Retry-After` (kept within 5–60 s, 30 s without one), keeping the PSP awake;
  these answers are not failed attempts. After 30 minutes of converting the job fails (222); a
  406 fails it at once (221). Until a job's first bytes, Downloads shows an empty bar under "RomM
  is converting it to CSO" for a job with a format, and each 202's wait under that.
  Many downloads are queued with one save (`skiff_jobs_add_many()`): every request is checked
  before any is queued, and a batch that would pass 64 unfinished jobs queues only those that fit.
  When a download finishes, the runner hands the job to the app (`skiff_jobs_config.downloaded`,
  on the worker thread, with neither queue lock held), with the size and CRC-32 of the file now at
  the target (a converted file's, not RomM's), before it saves the job as done, so the
  installer records the file in `installed.json` before the UI can show the job finished; the
  record takes the logical path (`games:/Game.iso`) back from the job's real one
  (`skiff_storage_logical_path()`). A record that cannot be saved leaves the file counted as copied
  by hand, which is never overwritten.
- **Small files replaced whole** (`config.ini`, the download queue, `installed.json`):
  `skiff_storage_replace_whole()`. FAT cannot replace a file in one step, so Skiff writes and syncs
  `<file>.tmp`, renames it `<file>.new` (so a `.new` file is always complete), syncs the device so
  that rename is on it, removes the file, renames `.new` into place and syncs again; on the PSP any
  sync flushes the whole device, directory entries included. `skiff_storage_read_whole()` (and the
  next replacement) first finishes one a power cut interrupted: a `.tmp` file is dropped, a `.new`
  file without the file is put in place, and one beside the file is dropped.
- **Installed state**: `app:/installed.json` (`include/skiff/install.h`) records every file Skiff
  installed: RomM id, RomM file name, logical path (`games:/Game.iso`, so it follows the device),
  size, CRC-32 and when, replaced whole like `config.ini`. A file RomM converted also records the
  size and CRC-32 of RomM's file it came from (`"source"`): the library compares those with what
  RomM lists, while Skiff's checks of its own copy use the file's. At most 512 records and 640 KB (512
  records with the longest names fit, so whatever is recorded can be saved); a file
  Skiff cannot read (cut, edited by hand, written by a newer Skiff) loads as empty, with a warning,
  and the next save first moves it to `installed.json.damaged`, so its records are never destroyed.
  A Memory Stick error while reading it, or too little memory to parse it (checked before parsing,
  since cJSON reports a failed allocation as a parse error), makes the next save refuse rather than
  replace the records with an empty list. At startup records whose file is
  gone (deleted on a computer or in the XMB) or no longer the recorded size (replaced outside
  Skiff) are dropped, so the library shows the game as not installed; a recorded game whose size or CRC-32 RomM now lists differently shows as changed.
  Games copied by hand are not recognised; they are only protected from being overwritten (below).
- **Logical roots**: code addresses `games:` (`<device>/ISO`), `saves:` (`<device>/PSP/SAVEDATA`)
  and `app:` (the EBOOT's folder). The device is the one the EBOOT runs from, read from `argv[0]`:
  `ms0:` for a Memory Stick, `ef0:` for a PSP Go's internal storage. `skiff_storage_resolve()` turns
  `games:/Game.iso` into a real path and refuses `..`, `.`, empty parts, `\` and `:`, so nothing
  resolves outside its root. Host tests point the roots at a temporary directory.
  `skiff_storage_mkdirs()` creates a missing folder and the ones above it (`ISO` on a new Memory
  Stick).

## Covers

`include/skiff/cover.h` (`src/cover/`) turns RomM's small cover into a picture the PSP's GE draws
as it is: 16-bit RGB565 (`GU_PSM_5650`), scaled down with area averaging (each source pixel
weighted by how much of an output pixel it covers, so any ratio keeps the picture's brightness) to
fit a 160×220 box and keeping its shape (a smaller cover keeps its size), transparency drawn over the placeholder grey.
Decoding a 240×320 cover takes about 0.3 s on a PSP-1000 ([hardware findings](hardware-findings.md#covers)), so it runs off the UI thread, and the
decoded picture (about 70 KB) is what the Memory Stick cache will keep.

- **PNG only**, with libpng 1.6.53: pspdev's package on the PSP, the same release built with the
  same default options in the host image. RomM saves every cover it downloads as PNG; artwork
  uploaded in its web UI keeps its own format (JPEG, WebP, GIF, AVIF), which Skiff refuses with
  210 and shows the game without a cover. stb_image, also in the toolchain, was not used: its own
  documentation says it is not meant for untrusted input, and a PSP has no memory protection.
- **Bounded**: a picture over 1024 pixels on a side, or an interlaced one over 1 MB decoded (every
  Adam7 pass touches every row, so it is read whole), is refused (211), as is anything cut short:
  the chunks after the picture are read too. Rows are otherwise streamed through the scaler, so a
  cover never exists whole at full size. libpng's state lives on the heap, not the calling
  thread's stack, and its errors come back as codes, never on stderr or as an abort.
- **Cached on the Memory Stick** in 64 slot files, `app:/covers/<rom_id % 64>.cov`: about 4.5 MB
  at most by construction, with no index to keep and no folder to list, and no text from RomM in a
  file name. A slot names the cover it holds (ROM id, CRC-32 of the server address and of the cover
  path with RomM's `?ts=`), so another ROM sharing the slot, another server or a changed cover is a
  miss and is overwritten; a header with the box size and a CRC-32 over the whole file turns a cut
  or edited file into a miss too, never garbage on screen. A hit is one read of about 68 KB. Writes
  are one write without a sync (a lost cover is fetched again), and whatever a slot file grows by
  needs 16 MB free beyond the 8 MB margin, so covers never take the last of the Memory Stick from
  downloads.
- **Shown on the details screen**, in a 160×220 box on the right with the text wrapped beside it
  from the first frame, so nothing moves when the cover arrives. Once the game's details are in
  (they decide whether it downloads), the browsing thread reads its slot, or fetches the cover from
  RomM, decodes and caches it; the app swaps it in. A cover is best effort: missing, in another
  format, damaged or lost with the connection, the box keeps its placeholder and `skiff.log` gets a
  line, never an error screen. Back stops a cover still loading, and a lost connection is only
  joined again for a request that needs it, never for a cover.
- **Tested** with PNGs written in memory by libpng's writer (every colour type and bit depth,
  interlaced, transparent, cut, and thousands of corrupted copies, some with their CRCs repaired so
  the damage reaches the decoder) under ASan and UBSan; the self-test decodes a 2×2 PNG on the PSP.

## Installers (the platform plugin seam)

An installer maps a RomM platform to where its games go:

```c
typedef struct skiff_installer {
    const char *romm_platform_slug;     /* "psp" */
    const char *const *extensions;      /* {".iso", ".cso", ".zso", NULL} */
    const char *const *convert_extensions;      /* {".chd", NULL}: RomM converts them */
    const skiff_romm_format *convert_formats;   /* CSO, ZSO, ISO, then STORED: by preference */
    const char *const *sheet_extensions;        /* NULL, or {".cue", NULL}: stands for several files */
    const char *const *playlist_extensions;     /* NULL, or {".m3u", NULL}: a game's discs */
    const char *const *archive_extensions;      /* NULL, or {".zip", NULL}: unpacked on arrival */
    const char *target_dir;             /* "games:", which is <device>/ISO */
    const char *folder_file_name;       /* NULL, or "EBOOT.PBP": a folder per game */
    skiff_err (*post_install)(const char *installed_path); /* optional */
} skiff_installer;
```

Seven installers are registered (`src/install/install.c`). PSP: `psp` → `.iso`, `.cso`, `.zso` (any
case) → `games:`, which is `<device>/ISO`. Emulated systems: `nes`, `snes`, `gb`, `gbc` and `gba`,
each a cartridge's one file (its own extensions) as stored → `roms:/<slug>`, which is
`<device>/ROMS/<slug>`, where the player points the emulator of their choice; the CRC-32 RomM lists
checks the download as for any stored file. A cartridge in a `.zip` (`archive_extensions`) is
downloaded whole and unpacked into the same folder under the zip's name with the system's first
extension: RomM 5.4+ takes a single zip's CRC-32 from its largest file (`hash_largest_member()`), so
that file is the game, and the check moves from the download to the unpacked game
(`skiff/unpack.h`, the download's `check` hook, `skiff_job.unpack_extensions`). The unpacker reads
the end record and central directory first and refuses the zip whole at the first problem (several
disks, ZIP64, encryption, a method other than stored or deflate, headers that disagree or overlap,
more than 64 entries, a largest file of another kind or over 64 MiB, error 224), then streams the
game through two 256 KB buffers into `<target>.unpack`, checks its CRC-32 against the zip's and
RomM's, and swaps it in for the `.part` file, which the download then renames as usual. A cancel or
a quit is asked about before every buffer and once more before the swap, so a cancelled update
never replaces Skiff's own copy (the zip's progress goes with it). A game left half unpacked by a
power cut is removed before the space check, its room counting as free. Space for the game is
checked before it is written; the manifest records the zip as the source and the game
as what is on the Memory Stick, as for a converted file. PS1: `psx` → `.pbp` as stored, or `.chd` converted by
RomM into PBP → `ps1games:`, which is `<device>/PSP/GAME`, each game in a folder named after its
file with the file as `EBOOT.PBP` (`folder_file_name`), where the PSP's own PS1 emulator runs it
under custom firmware. The library lists one platform at a time, in the app's table order (`APP_PLATFORMS`: PSP, PS1,
NES, SNES, GB, GBC, GBA); when RomM has more than one, the d-pad's left and right step to the
nearest one RomM has on that side (`app_platform_beside()`, `app_list_platform()`); the title has
a `<` or `>` on each side that has one, since the footer has no room for a sixth hint and the
Latin firmware font has no arrow glyphs. A game sent from RomM's web UI is
installed by its own platform's installer whichever is listed (`app_installer_for()`). Download
all makes the folder of every platform its games go to. Save sync
stays with PSP games. A folder Skiff did not make is never written into: a game folder that exists is
taken, even an empty one, and a cancelled download removes the folder it made
(`skiff_job.own_folder`). A converted EBOOT is checked before it takes its name
(`skiff_disc_image_check()`: the PBP header, a PARAM.SFO that says `CATEGORY` `ME`, and a
DATA.PSAR that starts as a PS1 disc). A PSP game stored as `.chd`, which
the PSP cannot run, is installable when RomM converts downloads (RomM 5.4, `?format=`):
`skiff_install_check()` says `SKIFF_INSTALL_NEEDS_CONVERSION`, and `skiff_install_format_for()`
picks the first of CSO (the smallest download over the PSP's Wi-Fi), ZSO and ISO that RomM offers.
The details screen knows what RomM offers (the ROM's `download_formats`) and says "Downloads as
CSO: RomM converts it first", or why it cannot be downloaded; lists, Download all and games sent
from RomM go by the heartbeat's `CONVERTO.ENABLED` and ask for CSO (a RomM that will not convert
one fails its download with 221). The file is named after the format (`Game.chd` →
`games:/Game.cso`), and Skiff's own converted copy keeps its place only in that format. A PS1 disc
stored as a `.cue` with its tracks is a ROM of several files, which RomM converts only when the
request names one of them: `skiff_install_entry_file()` picks the folder's only sheet
(`sheet_extensions`), with the whole ROM's size and CRC-32 so the manifest compares like with
like, and the job carries the sheet's RomM id (`skiff_job.file_id`), which the runner sends as
`&file_ids=` after the format (`skiff_romm_member_url()`). RomM lists no `download_formats` for
such a ROM, so the details screen goes by the heartbeat there too. A PS1 game of several discs is
a folder with an `.m3u` playlist of them (`playlist_extensions`), which RomM converts into one
multi-disc EBOOT. For a single disc, `skiff_install_entry_file()` prefers the cue sheet
for compatibility with older servers. Multiple sheets or a sheet alongside a CHD require
exactly one playlist. A playlist that is a ROM of its own, its discs
other ROMs beside it, is `SKIFF_INSTALL_LONE_PLAYLIST`: RomM converts one only from its game's
folder. Download all reads lists,
which carry a file only for a ROM of one, and leaves these games out. PS1 and the emulated systems are
table entries; see [Adding a platform](adding-a-platform.md). A ROM that is any other folder of several
files, a file with another extension, or a name RomM gives in a way Skiff cannot use
(`skiff_romm_name_status`) is listed but not installable, with the reason the UI shows.

**Never replacing a file Skiff did not install.** A download's last step renames its `.part` file
over the target, so `skiff_install_plan_download()` picks a target that can only hold Skiff's own
earlier copy of the same ROM file:

1. Skiff's recorded copy keeps its place (the download replaces it), as long as it is a file
   directly in the installer's folder (a record pointing anywhere else, such as a hand-edited one
   naming `config.ini`, is never a target) and still the size Skiff recorded; one of another size was replaced outside Skiff and is not
   touched. The CRC-32 is not checked, which would mean reading a whole game. A PS1 game's folder
   belongs to the ROM rather than to one of its files: when a second disc and a playlist join a
   `.cue`, or RomM renames the file, the update replaces the installed game and its record.
2. Otherwise the file's safe name in the installer's folder, unless a file is there that Skiff did
   not install for this ROM file (copied by hand, or another ROM's file whose name cleans to the
   same safe name, `a/b.iso` and `a:b.iso`, or differs only in case, which FAT ignores), another
   record holds the name, or a queued download is promised it.
3. Otherwise the name with the RomM id before its extension, `Game [1234].iso`, under the same
   checks (shortened between characters when long).
4. Otherwise the download is refused (`SKIFF_ERR_STORAGE_NAME_TAKEN`, 305): nothing is
   overwritten.

A plan is also refused when the manifest could not record the result (full, or a RomM id it
cannot store), so no download ends as a file Skiff no longer knows it owns.

A name whose `.part` or `.resume` file already exists counts as taken too: the download engine
would trust or delete those, and nobody queued them.

The plan is checked again when the download finishes: a job may replace the file at its target
only when the plan found Skiff's own copy there (`replaces_own` and its recorded size, kept in the
queue as the job's `replace_target` and `replace_size`), and only while the file there is still
that size. Otherwise a file that appeared at the target after planning (copied over USB between two
launches, say) stops the download with 305 instead of being removed, and the finished `.part` file
is kept, so a retry only renames it once the player moves the other file.

## Saves

PSP saves are folders under `PSP/SAVEDATA/` named after the game ID (`ULUS10064DATA00`,
`ULUS10064SYSTEM`). They are encrypted per game, not per console. RomM keeps a save as one file
per ROM and slot. Save sync needs RomM 5.4 (`skiff_romm_server_syncs_saves()`; browsing keeps 5.3)
and a token with the four save scopes; without them the Saves screen says so (215, or Pair again)
and nothing else changes.

- **The game ID comes from RomM.** RomM 5.4 reads each PSP disc's save ID when it scans
  (`save_target`, layout `folder-prefix`, on every ROM of a list:
  `skiff_romm_rom_summary.save_target`); Skiff reads no disc itself. Only a `folder-prefix` ID of 4
  to 16 `[A-Z0-9]` is used (`skiff_saves_target_valid()`). A ROM without one (scanned before 5.4, a
  `.pbp`, a file RomM cannot read as a disc) cannot sync, and says why. A game's saves are every
  folder starting with its ID, matched ignoring case (a listing may give 8.3 names in capitals);
  a folder whose `PARAM.SFO` has neither `SAVEDATA_PARAMS` nor `SAVEDATA_FILE_LIST` holds data a
  game installed, and is never collected, replaced or removed.
- **The unit** (`include/skiff/saves.h`): a game's folders travel together as one zip, since
  `PARAM.SFO` holds hashes of its folder's files and a game's folders refer to each other. Skiff
  writes argosy-sigil's PSP unit byte for byte (stored, files only, `<FOLDER>/<FILE>` in byte order,
  dated 1980-01-01, no extra fields) as `<save_target>.zip`, and reads the deflated units with
  folder entries that Argosy and grout write. It uploads to slot `autosave` as emulator
  `psp_console`, asking RomM to keep 10 versions of that label. RomM pairs saves by ROM and slot,
  whatever the emulator, and Skiff never sends negotiate's `emulators` filter, so a PPSSPP save
  another client put in `autosave` meets this PSP's. A unit from RomM is untrusted: its names,
  paths, counts (64 folders, 256 files, 64 MiB), methods and sizes are checked whole before
  anything is extracted (306), and local folders no unit may hold are not synced (307).
- **Hashes**: RomM's `content_hash`, the MD5 of the `name:md5` lines of a unit's files in name
  order, which is the same however a zip is compressed or ordered. Skiff computes it with its own
  RFC 1321 MD5 (`md5.h`), since Mbed TLS's PSA hashes need `psa_crypto_init()`, and so ARK, first.
  At launch a game whose folder listing (names, sizes, dates) matches its baseline's summary is not
  hashed again; Sync always hashes.
- **Skiff keeps its own baseline.** RomM remembers what a device synced only for that one version:
  once another device uploads, negotiate falls back to timestamps and may advise an upload over a
  newer save. So `app:/saves.json` (`saves_sync.h`) holds, per game, what both sides held at the
  last sync (RomM's save id and hash, the local hash, the folders' summary), and
  `skiff_saves_decide()` picks the transfer from hashes alone, never from clocks or negotiate's
  `action`: never a download over a local change, never an upload over a server change, a question
  when both sides hold different saves and both changed or there is no baseline (first sync, Pair
  again, new server), and always a
  question before an empty unit (a save deleted elsewhere) is restored or a save deleted on this
  PSP comes back (once the player chose to leave it deleted, only a later change in RomM is
  downloaded). Uploads carry `overwrite=false`, so RomM's 409 (212) stops one over a version
  this PSP has not synced, and the game is compared again; "Keep this PSP's" is the only
  `overwrite=true`. Skiff never deletes a save in RomM. Pairing again forgets the baselines (the
  ROMs' remembered IDs stay); a new server removes `saves.json`.
- **Restores are staged and journalled** (`saves_restore.h`), since FAT cannot replace a folder in
  one step. After a room check (stage, new folders, backup and journal, in whole clusters, plus the
  8 MiB margin), the unit is extracted to `app:/saves-work/stage/`, the live folders are backed up
  as a unit, a journal is written crash-safely, and only then are the live folders replaced, file
  by file, each synced; a folder the unit lacks is emptied and then removed (PPSSPP's rmdir removes
  a full one). At startup, before anything touches saves, `skiff_saves_recover()` redoes that last
  step from the stage (308, a notice) or, with a staged file missing or not its journalled size or
  the journal unreadable, leaves the folders as they are (309; the backup holds the old save). A
  recovery that fails otherwise blocks save sync until a launch finishes it.
- Restore includes each file in CRC and content hash checks. It omits a
  `._<name>` entry from staging and the replacement journal only when the
  same folder contains the matching ordinary file and the entry carries the
  macOS AppleDouble v2 signature. This avoids PSP FAT truncating `._DATA.BIN`
  to `._DA`. The local and server baselines already track separate hashes.
- **Backups**: `app:/saves-backup/<save_target>/<n>.zip`, made by every restore that replaces saves
  (a download, "Remove this PSP's", a backup restored), three per game and 32 MiB in all (the one
  just made is always kept), numbered across games so the oldest goes first without a clock.
  Settings → Saves → Backups restores one through the same restore.

The app (`src/app/app_saves*.c`, see [The app](#the-app)) syncs on the browsing thread, as calls
rather than jobs: `CALL_SAVES_CHECK`, `CALL_SAVES_APPLY` (one game's transfer), `CALL_SAVES_COMPLETE`
(closes RomM's sync session with the counts) and `CALL_SAVES_BACKUPS`. Sync needs no persistent
queue (the next check finds the same work, and the journal covers the one step that must finish),
and a new job kind would change `queue.json`'s version, which an older build drops whole. A check
lists the PSP ROMs RomM holds saves for (`has_saves`, paged, at most 128, never the whole library),
learns the IDs of games Skiff installed from their details (16 a check, remembered in
`saves.json`), lists `PSP/SAVEDATA`, hashes what changed, and negotiates in rounds of at most 32
ROMs (RomM answers for every slot of each, and Skiff reads at most 256 operations; a save ID more
ROMs share takes a round of its own), keeping the
`autosave` operations. It sets `restore_unlisted`, without which RomM leaves out a save this PSP
synced and then deleted. A save belongs to the ROM its baseline names, else the only installed ROM
with that ID, else the only PSP ROM with that ID RomM holds saves for (any slot), or of several
such ROMs the only one with a save in `autosave` (an ISO and a CSO of one game have separate saves
in RomM); otherwise the player syncs it from the game's details.

Uploads and downloads are long transfers (`skiff_http_request.long_transfer`): the 60 s limit on
the screen's requests does not apply; the connect timeout, the 30 s stall timeout and the stop
hook still do. An upload
writes the unit to `app:/saves-work/` and streams it, provided it still hashes as the check saw. A
download goes to `<save_target>.zip.part` there with `optimistic=false` and is checked against
RomM's hash before anything is restored (217); the local saves are hashed again just before (a
change since the check stops it), and `downloaded` then records it in RomM. A game and Skiff never
run at the same time, so a save is never read while a game writes it.

argosy-sigil is not linked: sigil has no PSP-only build (it compiles a second zlib, zstd and lzma
in), its restore is not atomic, and reading a disc's ID already happens on RomM's server.
`scripts/dev.sh sigil-check`, a step of CI's host tests job, builds sigil v1.0.0 at a pinned commit
and checks that both write the same unit and hash from one synthetic Memory Stick and each restores
the other's ([Testing](testing.md#sigil-cross-check)).

## Testing seams

- `net/` exposes a `transport` interface (`include/skiff/transport.h`). Host tests use a fake
  transport that replays recorded RomM responses and injects failures: timeouts, truncated bodies,
  a changed ETag (`tests/support/fake_transport.h`). The real curl transport is tested against a
  scripted local server and, in CI, against the integration RomM; see [Testing](testing.md).
- `storage/` exposes a `storage` interface (`include/skiff/storage.h`). Host tests use a POSIX
  implementation over a temporary directory (`src/platform/host/storage_posix.h`), wrapped by a
  fake that injects what a Memory Stick does to a long download: it fills up mid-write, a sync or
  rename fails, open file handles stop working as after a suspend, a folder cannot be created,
  listed (also part-way through), described or removed, or the device has a given amount of free
  space (`tests/support/fake_storage.h`). `storage/` roots
  point at a temporary directory on the host.
- The self-test checks what differs between host, emulator and hardware (C library, heap, clock,
  byte order) and grows with each layer. See [Testing](testing.md).

## Security design

### Transport

The PSP's built-in HTTPS stops at TLS 1.0 and cannot present client certificates, so Skiff
brings its own TLS stack: libcurl over mbedtls, behind the `transport` interface. Why it differs
from pspdev's packages is explained in [TLS on the PSP](tls.md).

pspdev's packages are too old to ship: curl 7.64.1 (2019) and mbedtls 2.28, out of support since
the end of 2024 and TLS 1.2 only. Skiff's toolchain image (`docker/toolchain.Dockerfile`, see
[Toolchain](toolchain.md#the-skiff-toolchain-image)) removes them and builds current curl and
Mbed TLS 4.1 LTS (TLS 1.3, supported until March 2029) from checksum-pinned archives. Mbed TLS 3.6
LTS was the original plan, but its support ends in March 2027, before Skiff's first networking
release would have had a meaningful life. The image is built from source in every build rather
than pulled from a registry, so there is no mutable published artifact to trust. wolfSSL is
excluded because its GPL-2.0 licence is incompatible with Skiff's MIT licence.

The `transport` interface (`include/skiff/transport.h`) takes a method (GET, or POST or PUT with a
body sent whole from memory, for RomM's JSON calls, or streamed from a reader callback, for a save's
upload), a URL, headers, `Range`/`If-Range` (GET only) and a body callback, and fills a small response record: status, ETag, Content-Length and
Content-Range, read by one header parser shared with the fake transport, plus the TLS version and
cipher suite of the connection, for logs. Custom headers from
`config.ini` are sent on every request and may not contain line breaks. Only URLs with an
explicit `http://` or `https://` are sent: curl would guess plain HTTP for a bare address and send
the token in the clear, so a server address without a scheme is a configuration error (402). The curl transport
(`include/skiff/curl_transport.h`) keeps one handle, and so one connection, per session. It sets no
limit on a whole transfer, since a download can take an hour; a connection that delivers nothing for
30 seconds (`SKIFF_CURL_STALL_TIMEOUT_S`) counts as a timeout instead. A request can also carry a
stop hook, asked about once a second even while no bytes arrive, so the caller can end a transfer as
soon as it knows the network is gone (Wi-Fi switch off, suspend) or the player cancels, instead of
waiting out the stall timeout.

A streamed body (`read_body`) has its exact size up front: curl sends it with `Content-Length`,
never chunked (a PSP saves a few bytes and RomM sees the size before the body), and like every POST
and PUT never with `Expect: 100-continue`, which would cost a round trip. The reader must give exactly that
many bytes, checked by `skiff_http_read_body()` for both transports: a file that shrank or grew
since its size was taken fails the request (1) instead of sending a body the server would store
cut. A streamed body is read once, so curl cannot resend it when a kept-alive connection turns out
dead under it; that request fails as a lost connection (111) and the caller retries it.

Every failure becomes one code (`skiff_net_error_from_curl()`, table-tested in
`tests/unit/test_net_errors.c` and checked against Caddy by the integration tests):

| What happened | Code |
|---|---|
| Name not found / connection refused / connect or stall timeout | 101 / 102 / 103 |
| TLS handshake failed | 104, or 106 with a client certificate configured |
| Server certificate rejected, clock plausible / clock before `SKIFF_TLS_CLOCK_FLOOR` | 105 / 108 |
| Server closed the connection right after the handshake (how a TLS 1.3 server refuses a missing or unaccepted client certificate); client certificate unreadable | 106 |
| Connection broke after the response started, without TLS, or on a connection kept from an earlier request | 111 |
| A kept-alive connection died under a streamed body, which curl cannot resend | 111 |
| The body callback, the body reader or the stop hook stopped the transfer (e.g. Memory Stick full or unreadable, Wi-Fi switch off) | the callback's code |
| Bad server address or unreadable CA file | 402 |

An HTTP response is not a network failure: callers map its status with `skiff_http_status_error()`
(401, 403, 404 → 200–202; 408 and 504 → 103; 502 → 102; other 5xx → 203). Downloads use
`skiff_http_download_status_error()`, which also reads a conversion's answers: 202 (RomM still
converting, ask again after `Retry-After`) → 220, 406 (no format asked for can be served) → 221.

Skiff sets no cipher list. Mbed TLS's default order offers ChaCha20-Poly1305 first for both TLS
1.3 and 1.2, and keeps AES-GCM and the rest for servers without it. On a PSP-1000 ChaCha20 decrypts
eight times faster than AES-128-GCM (3 MB/s against 0.37 MB/s), and with AES-GCM HTTPS downloads
drop from about 350 to 175 KB/s. Servers that honour the client's order pick ChaCha20, and so do
Go's (Caddy, Traefik), which read a client listing ChaCha20 first as one without AES hardware.
`tests/unit/test_host_tls.c` pins that order, so an Mbed TLS update cannot change it silently. The
integration tests check that the transport negotiates ChaCha20 with Caddy and still reaches a TLS
1.2 server that offers only AES-128-GCM.

Server certificates are checked against one CA file. The release ships Mozilla's root
certificates as curl publishes them (`cacert.pem` next to the EBOOT, about 190 KB), and
the app uses it while `config.ini`'s `ca_file` is empty (`SKIFF_APP_DEFAULT_CA_FILE`,
`skiff_app_transport_settings_from()`). A set `ca_file` replaces the bundle rather than adding to
it, so a private CA does not widen trust to every public one, and a player who wants both writes
both into one file. The bundle is a dated file pinned by SHA256 in
`docker/ca-bundle/fetch-ca-bundle.sh`, fetched into the toolchain image ([Toolchain](toolchain.md#the-ca-bundle)).
Skiff's Mbed TLS profile parses all 121 roots of the 2026-09-25 bundle (host build). The full list
is kept until the hardware tier measures its parse time and heap on a PSP; it is trimmed only if
that is slow.

For mTLS, client keys should be ECDSA P-256: on a PSP-1000, a TLS 1.3 handshake took 0.59 s
without a client certificate, 0.69 s with an ECDSA P-256 one and 2.07 s with RSA-2048 (median of
5). Connections are kept alive to pay the handshake once per session; a second request on a kept
connection needs none.

### Randomness for TLS

TLS is only as strong as its random numbers: they make the ECDHE keys and session keys. Mbed TLS's
built-in entropy sources only support Unix and Windows, so on the PSP the application must supply
one. The toolchain image compiles the built-in source out (`MBEDTLS_PSA_BUILTIN_GET_ENTROPY`) and
enables `MBEDTLS_PSA_DRIVER_GET_ENTROPY`: every random byte TLS uses, including inside libcurl, is
seeded from one function Skiff supplies, `mbedtls_platform_get_entropy()`. An EBOOT that links
mbedtls without it fails to link, so TLS cannot end up seeded from anything else.
`tests/security/tls_probe.c` verifies the routing on every PR.

Two constraints from Mbed TLS shape Skiff's source:

- **Full entropy per call.** TF-PSA-Crypto 1.x only accepts output credited at 8 bits per byte; less
  counts as failure. Skiff returns `PSA_ERROR_INSUFFICIENT_ENTROPY` rather than over-claiming.
- **Ready at startup.** libcurl calls `psa_crypto_init()` inside `curl_global_init()`, which seeds
  the DRBG there and then. The source must be able to answer before the user has touched anything.

The source is the KIRK crypto engine's hardware random generator. Only kernel mode can reach it, but
ARK-4 and ARK-5 export `sctrlKernelRand()` to applications (it runs KIRK's random command in kernel
mode), so Skiff needs no kernel module of its own. `src/platform/psp/kirk_entropy.c` passes KIRK's
32-bit words to Mbed TLS unmodified (Mbed TLS's random generator conditions its seed itself), behind
the health tests in `src/net/entropy.c`: SP 800-90B's repetition count and adaptive proportion
tests, which turn TLS off for the session if the generator repeats a word, alternates or cycles.

There is no fallback. Without ARK, or after a health failure, the hook refuses and TLS
initialisation fails. `skiff_psp_entropy_status()` tells the two apart, so the player sees what to
do: `SKIFF_ERR_NET_NEEDS_ARK` (install ARK) or `SKIFF_ERR_NET_ENTROPY` (generator failure, report a
bug). ARK counts as present only when `sctrlKernelRand()` is linked: `sctrlHENGetVersion()` alone
also answers on custom firmware without it, and on PPSSPP 2.0, which emulates ARK-4's SystemCtrl
but not `sctrlKernelRand()`. The KIRK probe checks that no-ARK path in CI. Skiff does not fall back
to the toolchain's default source, which derives its output from the clock
([TLS](tls.md#what-pspdev-provides)). The refusal covers plain HTTP too: since curl 7.57,
`curl_global_init()` always initialises TLS, so without entropy no connection of any kind can be
made.

KIRK alone is enough because its sequence does not restart: on a PSP-1000 with ARK-5 the
[KIRK probe](testing.md#kirk-probe) saw different output on each of 8 launches, power cycles
included. A 128-byte request (what Mbed TLS asks for) takes about 5 ms, and `psa_crypto_init()`
about 11 ms, once per session. The system timer, by contrast, restarts at every launch (each run
started at 5.92–5.95 s), so clock-derived seeds would repeat; nothing is mixed in from it.

### The PSP's clock

Certificate validation needs the right date, and the PSP's clock resets when the battery goes
completely flat. When the server's certificate is rejected while the clock reads earlier than
`SKIFF_TLS_CLOCK_FLOOR` (2026-10-01, before this code existed, so the clock cannot be right), Skiff
reports `SKIFF_ERR_NET_TLS_CLOCK` ("set the date") rather than an untrusted certificate: the date
has to be fixed before anything else about the certificate can be judged. The check reads the same
clock Mbed TLS verified against (`mbedtls_time()`). It cannot look at the reason for the rejection,
because curl's Mbed TLS backend does not report the verify flags. A clock set in the future is not
detected; it shows as an untrusted certificate. Skiff never takes the time from the server it is
trying to verify.

### Secrets on the Memory Stick

The token and the mTLS key sit in plain files on removable storage; the PSP has no secure storage.
Mitigations: one revocable token and certificate per device, and docs that say so plainly.

## Licensing of the binary

Skiff's code is MIT. The EBOOT also contains code from the toolchain and every linked package, and
the release zip ships all their licences in `third-party-licenses/`, collected by pspdev's
`psp-create-license-directory` (see `scripts/psp-packages.txt`). Notable cases:

- **pthread-embedded (LGPL-2.1+)** is linked into every pspdev program through newlib's locking.
  LGPL §6 lets players relink with a modified copy; Skiff meets this by publishing its complete
  source and build under MIT with a public toolchain.
- **mbedtls (Apache-2.0)** requires its licence in the distribution.
- **Mozilla's root certificates (MPL-2.0)** ship as `cacert.pem`, unmodified and so in their source
  form; `scripts/collect-licenses.sh` adds the MPL-2.0 text as `third-party-licenses/cacert/`.
