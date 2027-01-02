# Testing

Skiff is tested at four levels. The host, emulator and hardware run the same self-test
checks (`src/core/selftest.c`). The integration tier exercises the client against a local RomM server.

| Tier | Where | In CI | Command |
|---|---|---|---|
| Unit | Host (Linux/macOS) | ✅ gcc + clang, plain + ASan/UBSan, coverage ≥85%, sigil cross-check | `scripts/dev.sh test asan coverage sigil-check` |
| Emulator | PPSSPPHeadless | ✅ self-test, TLS probe, KIRK and network probes and benchmark (no ARK), UI prototype (headless) | `scripts/dev.sh psp selftest tls-probe kirk-probe net-probe ui-proto bench` |
| Integration | Docker Compose | ✅ server checks, Home, downloads and save sync | `scripts/dev.sh romm-up romm-check romm-test romm-down` |
| Hardware | Real PSP over PSPLINK | ❌ manual | see below |

## Unit tests

- Framework: [Unity](https://github.com/ThrowTheSwitch/Unity). One executable per module in
  `tests/unit/test_<module>.c`, registered with `skiff_add_unit_test()` in `tests/CMakeLists.txt`.
- Tests narrate with `TEST_PRINTF` so a failure in CI shows what was being checked.
- Coverage counts portable code only (`src/` minus `src/platform/`).
- Tests that use the network layer link the same curl and Mbed TLS as the EBOOTs, built into the
  host image, with `skiff_add_tls_unit_test()`.

### Test doubles (`tests/support/`)

- **Fake transport** (`fake_transport.h`): a `skiff_transport` that replays the RomM responses in
  `tests/fixtures/romm/` and injects failures: a timeout or lost connection after N body bytes, a
  refusal before any response, a file that changed on the server, a server that ignores ranges. It
  answers `Range`/`If-Range` from the recorded body as RomM does (206, 200 on a stale ETag, 416 past
  the end), asks the request's stop hook before the response and each chunk, and logs every
  request. Layers above `net/` (`romm/`, `jobs/`) test against it, so an API change shows up as a
  failing test rather than a crash on a PSP.
- **Local HTTP server** (`local_http_server.h`): a scripted server on `127.0.0.1` that sends exact
  bytes back (a cut-off body, a stalled connection, garbage to a TLS client), for the curl
  transport's tests without a network.
- **Fake storage** (`fake_storage.h`): wraps the POSIX storage (`src/platform/host/storage_posix.h`)
  over a temporary directory (`temp_dir.h`) and injects Memory Stick failures: full after N bytes, a
  failing read, sync or rename, every open file handle lost after N writes (as a suspend may do), limited
  to paths with a given suffix such as `.part`. `tests/unit/test_download.c` drives resumable
  downloads through it and the fake transport: cuts at every stage, a changed ETag, a server
  without ranges, error pages during a resume, a wrong CRC-32, and each Memory Stick failure, each
  followed by the attempt that completes the file.

The fixtures are recorded, not written by hand: `scripts/dev.sh romm-record` starts a fresh test
RomM with a 4 KiB synthetic file, saves each response byte for byte (CRLF headers, de-chunked body;
`Date` and `Set-Cookie` dropped) and stops the server. Review the files before committing: they
must hold synthetic data only, never a token. The hygiene hooks leave `tests/fixtures/` untouched so
the bytes stay exact.

The save units in `tests/fixtures/saves/` are made by `make_units.py` in the same folder
(`python3 -I tests/fixtures/saves/make_units.py tests/fixtures/saves`, in the host image) from
synthetic save folders: argosy-sigil's stored unit byte for byte, which Skiff's writer must match,
and the deflated and streamed shapes Argosy and Go's zip writer produce. All three carry the
content_hash RomM 5.4.0 computed for the same files in a live probe. The crafted units the reader
must refuse are built in the test itself (`tests/unit/test_saves_refusals.c`).

### Sigil cross-check

`scripts/dev.sh sigil-check` (CI runs it in the host tests job) fetches argosy-sigil v1.0.0 and its
two submodules at pinned commits, checked by SHA256 (`tests/sigil/fetch-sigil.sh`), builds it with a
small driver in the host image, and runs `tests/sigil/check.sh` on one synthetic memory stick
(`tests/sigil/make_tree.py`): Skiff and sigil (layout `psp_console`) must collect the same unit, byte
for byte, with the content_hash RomM's own algorithm gives; sigil must restore Skiff's unit, and
Skiff sigil's, with every file of the game's folders and nothing of the install or the other game.
It ends with `SIGIL CHECK OK`. sigil stays a test tool: nothing of it is linked into Skiff.

## Emulator tests

`tests/emulator/run_eboot.sh <EBOOT> <NAME>` boots a check EBOOT in PPSSPPHeadless and passes only
when the output contains `SKIFF <NAME> OK`. It runs `skiff_selftest` (`SELFTEST`),
`skiff_tls_probe` (`TLS PROBE`, see [Security probe](#security-probe)), `skiff_kirk_probe`
(`KIRK PROBE NO ARK`, see [KIRK probe](#kirk-probe)), `skiff_net_probe` (`NET PROBE NO ARK`, see
[Network probe](#network-probe)), `skiff_ui_proto` (`UI PROTO HEADLESS`, see
[UI prototype](#ui-prototype)), `skiff_bench` (`BENCH NO ARK`, see [Benchmark](#benchmark)) and
`skiff_resume_probe` (`RESUME PROBE NO ARK`, see [Resume probe](#resume-probe)) and `skiff_jobs_probe`
(`JOBS PROBE NO ARK`, see [Jobs probe](#jobs-probe)), and `skiff_app_smoke` (`APP SMOKE`, see
[App smoke test](#app-smoke-test)). PPSSPPHeadless writes the
program's stdout to its own stdout and its full log (`-l`) to stderr; the script checks the former
for the marker and prints the end of the log when the marker is missing. The first local run builds the
PPSSPP image, which takes several minutes; later runs reuse it.

PPSSPP does not emulate the PSP's Wi-Fi hardware or real Memory Stick timing, so networking and
storage behaviour must also be checked on hardware. Its timings mean nothing either: frame and load
times count only from a PSP.

PPSSPP 2.0 serves `flash0:` (where the firmware fonts live) from a NAND directory that is empty
unless a firmware is installed, so the script passes `--nand` pointing at PPSSPP's bundled assets
(`SKIFF_PPSSPP_NAND`, set by `docker/ppsspp.Dockerfile`).

## Launcher verification

For the isolated LAN session, use [Skiff Field Test](field-test.md). It
includes an automatic 222 MHz timing run, a simulated handoff failure, live
downloads and a separate synthetic save tree.

Use [Launch Lab](launch-lab.md) for the real PSP checklist and the separate
`Skiff Launcher Test` installation. Keep one matched build for a hardware session.
On a fresh checkout run the following before installing anything.

```sh
scripts/dev.sh launch-lab launcher-test
bash tests/hardware/lab/install-check.sh
scripts/dev.sh offline ui-hardware
scripts/snapshots.sh --check
```

`launch-lab` builds original homebrew, checks parameter construction for ms0 and ef0
and tests unsupported firmware in PPSSPP. `launcher-test` uses a private emulated stick
and the real UI, caller, queue and storage. The emulator test advertises capabilities
only to the controller, selects the four games and requires correct format, no TLS
startup and full teardown between attempts. It never invokes LoadExec. Reinitialisation
exercises the path used after a returned launch. Verify actual error screens and
firmware behaviour on hardware. `offline` separately tests dummy downloads and browsing.
The host app and queue suites cover invalid paths, unavailable firmware, startup and
reconnect, missing files, pause and retry, save guards, update selection and suspend.

Both `ui-hardware` archives target `PSP/GAME/Skiff`. Use the separate
`launcher-test` installer for side-by-side testing. It never unpacks a release archive.

### Launcher branch test results

On 24 December 2026 all 37 host executables passed with GCC and Clang, including
the address and undefined behaviour sanitizer runs. Portable line coverage was
95.1%. The disposable RomM server passed its checks and 42 integration cases,
including pairing, resume, conversion, save round trips and mixed library restart.
The local test server was removed after the run.

PPSSPPHeadless passed all four offline selections and teardown cycles, the
29 self-test checks, the no-ARK checks, the cold, warm and interrupted synthetic
runs and pixel comparison of all 28 current gallery frames. See
[hardware findings](hardware-findings.md#native-launcher-verification) for
the separate console evidence.

### View timing on a real PSP

```sh
scripts/dev.sh view-test
scripts/view-test.sh install "/Volumes/PSP 64"
```

The build first runs in PPSSPP. It requires six successful background writes,
a final saved view of Cards and no frame of 33 ms or longer during the changes.
The measurement includes the frames waiting for each write to complete.
The installer creates only `PSP/GAME/SkiffViewTiming` and refuses an existing
folder. Eject, leave USB mode, then open **Skiff View Timing** once. Leave the
controls alone for about 15 seconds. The test returns to XMB by itself.
Reconnect USB and run `scripts/view-test.sh results "/Volumes/PSP 64"`.
Collect the report and the six corresponding timing entries before another
run. Check for `SKIFF VIEW TEST OK`, six `config write: caller` lines with
`result 0` and `slow=0` in all three frame groups. The probe reads the CPU
frequency at exit and leaves the clock unchanged. Record the reported value
when comparing runs. The test has no server credentials or launch adapter.
Its four sample rows exist only in memory. See [measurements](home.md#view-timing-test).
The [Field Test](field-test.md) includes a separate **Skiff View 222** build.
It checks both clocks on every measured frame and saves a Spanish font
comparison after measurement.

## Release zip

`scripts/dev.sh package` checks the zip it writes: it must hold `PSP/GAME/Skiff/EBOOT.PBP`,
`cacert.pem` (the app's default CA bundle), `LICENSE.txt` and the licences that are always collected
(pspsdk, newlib, pthread-embedded and `cacert`). A missing entry deletes the zip and fails the
command. CI runs it in the `psp-release` build on every PR, and the release job runs it again.

## Integration server

`tests/integration/` runs a disposable RomM behind a TLS proxy, for the integration tests and for
the PSP's network checks:

- RomM 5.4.0 and MariaDB, with nothing published but the proxy. Every image is pinned by tag and
  digest in `compose.yaml`.
- Caddy in front, on four ports: `8080` plain HTTP (for comparison only), `8443` TLS, `8444` TLS
  that requires a client certificate signed by the test CA, and `8445` TLS 1.2 with AES-128-GCM
  only (a server without ChaCha20, for the transport's fallback; not published on the LAN).
- `gen-certs.sh` creates the test CA, the proxy's certificate (`localhost`, `proxy`, `127.0.0.1`,
  plus the LAN address with `romm-lan`) and client certificates, ECDSA P-256 and RSA-2048, plus one
  from an untrusted CA. They are kept while valid, so copies on a PSP keep working; the proxy's
  certificate is reissued when its addresses change.
- `seed.py` runs inside the RomM container. It creates the admin, writes a synthetic 1 MiB file to
  the `psp` platform (the same bytes every run) and a second, small one named
  `Skiff Extra #2 (Café & Co+).iso` (a second ROM for paging, and a name that only downloads when
  `#`, `&`, `+` and `é` are percent-encoded), scans them (the large one first, so it is always
  ROM 1 and the small one ROM 2, as the recorded fixtures expect) and creates an API token. It
  uploads a synthetic 600×800 PNG cover for the first, as the web UI uploads custom artwork, which
  RomM resizes into a 240×320 small cover; the server has no metadata providers, so it is the only
  cover. The second gets none: every ROM update in RomM (5.3 and 5.4) also cleans the file's name on disk,
  which would drop its `+`. The first is also the admin's favourite, kept as RomM's web UI keeps
  favourites: a private collection named "Favorites" marked as favourites. For the Collections
  screen, the admin also keeps a collection holding both ROMs ("Skiff Shelf"), an empty one and a
  smart one RomM fills from a saved search (the second ROM); a second user, a viewer, keeps a
  public collection holding the second ROM and a private one holding the first. A second API token
  holds `collections.read` as well; the first does not. A third scan adds a synthetic PSP disc,
  `Skiff Save Disc.iso` (an ISO 9660 image holding only `UMD_DATA.BIN` with the made-up game ID
  `SKIF-00002`, no game in it): RomM reads its save ID (`save_target` `SKIF00002`, layout
  `folder-prefix`), which save sync and its tests use. `romm-record` leaves it out
  (`SKIFF_SAVE_DISC=0`), so the recorded lists keep their two ROMs. A last scan adds a game of
  another platform, `Skiff Foreign Game.iso` (2 KiB of synthetic bytes in a `ps2` platform, which
  the PSP can never play), unless
  `SKIFF_FOREIGN_ROM=0`: RomM lets a player send any platform's game to the PSP (Install on
  device), so the install tests send it and Skiff refuses it (219). Scanned after the PSP ROMs
  above, it leaves their ids as they were; `romm-record` keeps it (`SKIFF_FOREIGN_ROM=1`), and
  `romm-test` finds its id in `romm.json` (`foreign.rom_id`).
- Download conversion is on, as an admin turns it on: `ROM_CONVERTO_ENABLED` in `compose.yaml`, and
  `converto.download_conversion_enabled` in a read-only `config.yml` (scans stay as they were:
  `scan_metadata` off). A download may then ask for another format (`?format=cso`), which RomM
  makes with the rom-converto it ships. A last scan adds two synthetic PSP discs stored as CHD,
  which a PSP cannot run: `Skiff Convert Disc.chd` and `Skiff Convert Slow.chd` (64 KiB ISO 9660
  images like the save disc's, game IDs `SKIF-00003` and `SKIF-00004`, seeded bytes then zeros,
  compressed by that rom-converto), unless `SKIFF_CONVERT_DISCS=0`. RomM converts the first at once.
  `rom-converto-delay.sh`, mounted ahead of the real binary on RomM's `PATH`, holds the second's
  conversion back 20 s, past the 15 s RomM holds a download that started one, so that download is
  answered 202 every time. RomM reads their save IDs from the CHDs (`SKIF00003`, `SKIF00004`), as
  from the save disc. `romm-record` records the other fixtures without them, then adds them
  (`seed.py convert-discs`) and records the conversion fixtures (`record-conversion-fixtures.sh`).

| Command | What it does |
|---|---|
| `scripts/dev.sh romm-up` | Starts a fresh server on `127.0.0.1` (new secrets, empty volumes, about a minute) |
| `scripts/dev.sh romm-lan` | The same with the TLS ports on the LAN, for a PSP; the address is detected, or set `SKIFF_LAN_IP`. Plain HTTP stays local unless `SKIFF_LAN_PLAIN_HTTP=1` |
| `scripts/dev.sh romm-check` | Checks what the client relies on (below); ends with `SKIFF INTEGRATION SERVER OK` |
| `scripts/dev.sh romm-test` | Runs the host build's transport against it ([below](#integration-tests)); ends with `SKIFF TRANSPORT INTEGRATION OK` |
| `scripts/dev.sh romm-record` | Records the fake transport's fixtures from a fresh server, then stops it |
| `scripts/dev.sh romm-down` | Stops it and deletes its volumes |

There is one test RomM per machine, since the ports are fixed. The commands refuse to touch one
that another checkout (a parallel worktree) started.

With `SKIFF_REGISTRY_MIRROR` set (CI sets `mirror.gcr.io`), the server's Docker Hub images are
pulled from that mirror, same tags and digests, through `build/integration/compose.mirror.yaml`:
Docker Hub limits anonymous pulls, which GitHub's shared runners reach.

`romm-check` (CI runs it on every PR) checks:

- plain HTTP and HTTPS reach RomM, at the version pinned in `compose.yaml`;
- TLS 1.2 and 1.3 both work over HTTP/1.1, and a client that sends no SNI (a PSP connecting by IP
  address) still gets the test certificate;
- a client without the test CA is refused;
- the mTLS port refuses no certificate and the untrusted one, and accepts both test client
  certificates;
- the API refuses requests without the token and accepts it;
- RomM reports the seeded file's size, CRC32, MD5 and SHA-1, and the download matches;
- `Range` with the current ETag in `If-Range` resumes (206), and a stale ETag restarts with the
  whole file (200);
- the heartbeat reports download conversion; `?format=` listing the stored format serves the stored
  file as it is (`iso,cso` on the payload, `chd` on a convert disc); both convert discs are offered
  as `cso`, `zso` and `iso` (`download_formats`); a format RomM cannot make is refused (406);
- `HEAD ?format=cso` before converting answers 202 with `Retry-After: 30` and starts nothing;
  `GET ?format=cso` brings a CSO of the seeded ISO named `.cso`, with an ETag and its length; a
  resume of it either continues (206) or restarts with the same CSO (200), and the check prints
  which: RomM refreshes a served copy's modification time, which nginx's ETag is made of;
- the slow disc's download is answered 202 with `Retry-After: 30` and no body, and the conversion
  goes on: asking again brings the CSO.

Both `romm-check` and `romm-test` clear the disposable server's conversion cache before running.
This allows repeated runs to exercise the initial HTTP 202 response while RomM converts a disc.

### Integration tests

`romm-test` (CI runs it after `romm-check`) builds `tests/integration/test_transport_romm.c`,
`tests/integration/test_download_romm.c`, `tests/integration/test_client_romm.c`,
`tests/integration/test_pairing_romm.c`, `tests/integration/test_saves_romm.c` and
`tests/integration/test_home_romm.c` on the host and runs them on the compose network. The first checks the error codes a player would see, over the TLS stack the PSP uses:

- HTTPS through the test CA works, and without the CA the server is untrusted (105);
- with the clock set to 2000 (a PSP whose battery ran flat) the failure is the clock (108); with
  the clock in 2100 it is an untrusted certificate (105);
- both client certificates pass the mTLS port; no certificate, or one from the untrusted CA, gives
  106;
- plain HTTP works; an unknown host gives 101 and a closed port 102;
- a second request reuses the connection (no new handshake);
- the token is required (401 maps to 200), the whole file downloads, a `Range` with the current
  ETag resumes with exactly the missing bytes, and a stale ETag restarts with the whole file.

The second runs resumable downloads (`include/skiff/download.h`) into a temporary directory: a
download stopped at 40% by its stop hook continues on a new connection with 206 from the saved
offset, a `.resume` file with an ETag the server no longer has restarts with 200, and both match
the seeded CRC-32; a wrong expected CRC-32 gives 206 and leaves no file behind. Then downloads RomM
converts: the fast CHD asked for as `cso`, `zso` and `iso` takes its size from the response and
passes the disc image check in each format (the ISO is the seeded disc's size), and the slow CHD
asked for as `zso` is answered 202 with `Retry-After: 30` and arrives when asked again (with the
app's 30 s stall timeout, since RomM holds the first request 15 s).

The third drives the RomM client (`include/skiff/romm.h`): the version check passes, the `psp`
platform holds the five seeded ROMs, pages of one ROM return each once and then an empty page, a
full page lists them in name order, the save disc's list item and details carry the save ID RomM
read from it, as from the two CHD discs (the others none), RomM 5.4 syncs saves, the second file's details match the seed, and its download URL,
built from the name with reserved characters, brings back exactly its bytes; the seeded cover comes
back without the token from the URL its ROM's details give, the other ROM has none, and a cover
RomM lacks is a 404; the payload's details carry the description and facts the seed entered as the
web UI does (its typographic punctuation comes back ASCII, its release date as 2010), the other
ROM's none; the favourites list holds the seeded favourite with its file; the token with
`collections.read` lists the admin's three collections and the viewer's public one (not the
viewer's private one, nor the favourites), while the other token's request is refused (201, RomM's
403); each collection's games list with `roms.read` alone, and the viewer's private collection
lists none (RomM 5.4 checks the owner); a wrong token is a RomM refusal (200). Then games sent
from RomM's web UI (`include/skiff/romm_installs.h`): a PSP paired with every scope registers
`remote_install`, the admin sends it the payload and the foreign ROM as the web UI does, and the
PSP claims both (oldest first), finds the foreign ROM is not on the `psp` platform and reports it
failed with the Spanish 219 sentence, reports the payload done (a second report is 202), finds
nothing left to claim, and turns `remote_install` off, after which RomM refuses the web UI's send
(400); the seed's API token, not bound to the device, is refused the claim (218). `romm-record` records the same calls for the fake
transport (`tests/integration/record-installs-fixtures.sh`): three sends (the payload, the extra
ROM and the foreign ROM) claimed twice, reports `done`, `already_installed` and `failed`, a repeat
(404) and a still-pending one (409), an empty claim, register off, and a token that only browses
refused the claim and the register (403), with synthetic device ids.

The fourth pairs with RomM (`include/skiff/romm_pairing.h`): a pairing starts, a poll before the
admin approves is not approved, the admin approves through RomM's own endpoint (as its web UI does),
the next poll brings a token that lists the `psp` platform and the favourites and downloads the
seeded file with only the scopes Skiff asked for, while RomM's collections answer 403 (they need
`collections.read`), and asking again with the spent code is an expired pairing (208); a
pairing the admin refuses ends with 207. A pairing that runs out of time is left to the unit tests:
RomM gives every pairing 10 minutes. `romm-record` also records the flow's answers for the fake
transport (`tests/integration/record-pairing-fixtures.sh`), with every code, token and id replaced
by a synthetic value of the same length.

The fifth syncs a save between two PSPs paired with every scope (`include/skiff/romm_saves.h`), in
a slot of its own each run so it can run again on the same server: A's negotiate says upload and
its upload comes back with RomM's hash equal to Skiff's, B's negotiate offers it as a download that
arrives byte for byte, `downloaded` and `complete` succeed and B's next negotiate is a no-op, B's
own upload passes RomM's guard while A's, without overwrite, is refused (212). Then a save folder
makes the whole trip on the save disc: A collects `SKIF00002DATA00` into a unit as the app does
and uploads it, RomM hashes it as Skiff does and lists the disc among the PSP ROMs with saves
(`has_saves`), B reads the save and finds A's device named, negotiates it as a download, checks
its hash and restores it byte for byte; after `downloaded`, B's negotiate without the save leaves
it out, and with `restore_unlisted` offers it back. `romm-record` records the same exchanges for
the fake transport (`tests/integration/record-saves-fixtures.sh`), plus A reading B's save (its
device) and a token that only browses refused negotiate (403), with synthetic save units (stored zips of
made-up `SKIF00001…` folders, kept as `tests/fixtures/romm/save-unit-*.zip`) and synthetic device
ids.

The Home tests use the default app controller and a temporary directory as a Memory Stick.
The standard seed adds synthetic PS1, NES, SNES, GB, GBC and GBA games. The separate
hardware library (`SKIFF_LIBRARY_ROMS`) and recorded fixtures keep their original data.

- Open all seven systems and check their counts. Wrap to game 27 of the NES library,
  switch presentations and return to the same selection.
- Open a collection containing 35 games. Check that the 34 supported games span two
  pages, then filter down to its two PSP games and return to the same collection.
- Open mixed Favourites, check the selected cover is reused in Details, then use Download
  all. Verify the seven files on disk and check Recently installed before and after restart.
  Delete the GBA file and restart again to check that its installation record disappears.
  The PS2 game belongs to both mixed sources and must be excluded from each.

These tests make real HTTPS requests to the Docker server. The host runs app calls and
queue jobs one at a time. [PPSSPP scenarios](home.md#reproduce) exercise the PSP browsing
thread and renderer separately. Physical Wi-Fi, suspend and Memory Stick timings need a PSP.

`romm-record` also records downloads RomM converts, for the fake transport
(`tests/integration/record-conversion-fixtures.sh`), once the other fixtures are recorded and
`seed.py convert-discs` has added the two CHD discs: the heartbeat with conversion on, a disc's
details (`download_formats`), `?format=rvz` refused (406), `?format=cso` bringing the CSO, a resume of
it a second later that RomM answers with the whole file (200, the ETag changed), and the slow disc's
202 with `Retry-After`. The files before them stay recordings of a server without the convert discs.

Everything generated lives in `build/integration/` (git-ignored):

- `certs/`: copy `ca.crt` and a client certificate and key to the PSP;
- `romm.env`: the secrets, including the web UI password for the user `skiff`;
- `romm.json`: the seeded files' IDs, sizes, hashes and cover paths, and the API token;
- `romm-convert.json`: with `romm-record`, the convert discs it added after the other fixtures.

The keys and the token are test material for a server that only lives on your machine: never
commit them, and do not reuse them anywhere else. The proxy container only gets the server's key
and the CA certificate. With `romm-lan` the server is reachable by anyone on your network until
`romm-down`.

### RomM 5.6.0-alpha.1 compatibility check

A separate run used the official alpha image with rom-converto 0.29.0.
The normal suite remains pinned to 5.4.0. Of 42 integration cases, 38 passed
unchanged. The version check and three Home cases passed after the test harness
expected the newer-server warning and dismissed it before browsing. Skiff now
recognises 5.6 as tested. The unit tests check that 5.6.0-alpha.1 opens the
library directly and 5.7 shows the warning once. Pairing, remote installs,
save upload and restore ran against the disposable server.

For the PS1 check, use a homebrew CHD, a CUE with its BIN and a separate folder
containing two discs and their M3U. With conversion enabled and no `psp.keys`,
both single-disc downloads passed Skiff's validator. The playlist returned HTTP
406 and left no installed game. After [configuring the server](../guide/07-ps1-games.md#multi-disc-server-setup),
two downloads from game details produced identical 2,256,314-byte EBOOTs.
Each had one PSTITLEIMG header pointing to two PSISOIMG sections. The host app
found the game in Recently installed after restart. The [PSP-1000 run](hardware-findings.md#combined-branch-on-the-psp-1000)
confirmed the live download, launch and both entries in the POPS disc menu.
The homebrew demo never requests a disc change.

## Hardware tier

Run before merging changes to `src/net/`, `src/storage/`, `src/platform/psp/`, or a toolchain
bump. Record the PSP model and firmware in the PR.

### From the XMB (no PSPLINK, nothing to install)

Every check EBOOT also writes its output to `result.txt` next to its `EBOOT.PBP`, flushed line by
line, so a run started from the XMB can be read back from the Memory Stick.

1. Build: `scripts/dev.sh psp`.
2. Put the PSP in USB mode (or use a card reader), then `scripts/memstick.sh install <mount>`
   (e.g. `/Volumes/PSP`). It copies the app's `cacert.pem` next to its EBOOT too. Eject.
3. On the PSP, from Game → Memory Stick, run **Skiff self-test** and **Skiff TLS probe**. Each
   returns to the XMB when done.
4. Back in USB mode: `scripts/memstick.sh results <mount>` → expect `SKIFF SELFTEST OK` and
   `SKIFF TLS PROBE OK`. A missing or truncated `result.txt` means the EBOOT crashed; its last line
   shows how far it got. The self-test's last line, `free space ms0: <bytes> bytes (<MiB> MiB)`,
   should match the free space the XMB shows (Settings → System Settings → Memory Stick, or System
   Storage on a PSP Go) to within 1 MB: it is what downloads check before they start.
5. Run **Skiff**: check the version on screen (Settings → About); HOME → Quit must exit without
   freezing (START does not quit: HOME → Quit is the way out).
6. `scripts/memstick.sh uninstall <mount>` removes the folders when done (it keeps nothing else).

The **Skiff KIRK probe**, **Skiff network probe**, **Skiff benchmark**, **Skiff resume probe** and
**Skiff UI prototype** are installed too; run them only when working on entropy (see
[KIRK probe](#kirk-probe)), networking (see [Network probe](#network-probe) and
[Benchmark](#benchmark)), downloads (see [Resume probe](#resume-probe)) or the UI (see
[UI prototype](#ui-prototype)).

### Over PSPLINK

1. Set up PSPLINK ([debugging](debugging.md)) and build: `scripts/dev.sh psp`.
2. In `pspsh`: `./build/psp/skiff_selftest.prx` → expect `SKIFF SELFTEST OK`, and
   `./build/psp/skiff_tls_probe.prx` → expect `SKIFF TLS PROBE OK`.
3. Run the app: `./build/psp/skiff.prx`, check the version on screen, quit with HOME → Quit, and
   check it returns cleanly.

From the networking release on, the hardware tier adds: joining the TKIP test SSID; an HTTPS
request to a test RomM; TLS 1.3 (or 1.2 with ECDHE) confirmed in a packet capture; a proxy rejecting a
missing or wrong client certificate; a download interrupted (Wi-Fi switch off) and resumed; and
installing a homebrew ISO that then boots from ARK-5.

## Security probe

`scripts/dev.sh tls-probe` runs `tests/security/tls_probe.c` (CI runs it on every PR). It checks that
libcurl uses Mbed TLS 4.1 with HTTP and HTTPS only, and that TLS randomness comes **only** from
`mbedtls_platform_get_entropy()`: the probe's version of that hook refuses every request, and both
`psa_crypto_init()` and `curl_global_init()` must then fail after calling it. If anything else could
seed TLS, they would succeed and the probe fails.

## KIRK probe

`tests/security/kirk_probe.c` measures the KIRK crypto engine's random generator, read through ARK's
`sctrlKernelRand()`, and Skiff's entropy hook built on it. On a PSP with ARK it reports, per run:

- how long a 128-byte gather (one Mbed TLS entropy request, 32 calls) takes, next to the same gather
  from the C library's `getentropy()` (the toolchain's default source) as a baseline;
- 1024 KIRK values checked for repeats, bit balance and byte distribution (the baseline is timed
  only);
- Skiff's TLS stack seeded by the real hook: `psa_crypto_init()` and `curl_global_init()` must
  succeed (their times are reported), and two `psa_generate_random()` draws must differ;
- last, a request the hook does not support (non-zero flags) must be refused and turn the status to
  `SKIFF_ERR_NET_ENTROPY`.

It ends with `SKIFF KIRK PROBE OK`/`FAIL` (a baseline failure or an unwritten log also fails the run)
and appends a fingerprint line (uptime, the first KIRK values in `first=`, and all timings) to
`kirk-log.txt`, after comparing its `first=` values with every earlier run in that file: a match
fails the run, since it would mean KIRK produced the same sequence twice, e.g. restarting it after
every power-on. Run it several times, power-cycling the PSP in between; a single run has nothing to
compare against.
`scripts/memstick.sh results` prints both files.

Without ARK's `sctrlKernelRand()` there is nothing to measure, so the probe checks instead that
Skiff's hook refuses, TLS fails closed, and the reason reported is `SKIFF_ERR_NET_NEEDS_ARK`
(`SKIFF KIRK PROBE NO ARK OK`). PPSSPP 2.0 emulates ARK-4's SystemCtrl but not `sctrlKernelRand()`,
as other custom firmware may, so that is what CI runs (`scripts/dev.sh kirk-probe`).

## Network probe

`tests/hardware/net_probe.c` makes the first HTTPS requests from a PSP, against the
[integration server](#integration-server). It uses Skiff's network layer
(`src/platform/psp/net_psp.c`) and its real entropy hook, and checks:

- **Wi-Fi:** it joins the access point of a saved Network Settings profile, without the network
  picker, and reports the time and the IP address;
- **HTTPS:** the heartbeat request is trusted through the test CA, and runs over TLS 1.3, or TLS 1.2
  with an ECDHE key exchange (version and cipher suite are reported). A client that trusts a
  different CA must fail to verify the server's certificate;
- **Client certificates:** the mTLS port refuses a request without one and one from an untrusted CA
  (TCP connects, then TLS ends before any HTTP response). It accepts the ECDSA P-256 and RSA-2048
  test certificates. A missing certificate file fails the run as a setup error, never as a refusal;
- **Handshake times:** the median of 5 fresh connections for HTTPS and for each client certificate
  type;
- **Keep-alive:** a second request on the same connection needs no new handshake;
- **Plain HTTP:** one request, for comparison, when the server publishes it on the LAN
  (`SKIFF_LAN_PLAIN_HTTP=1 scripts/dev.sh romm-lan`); skipped otherwise;
- **Skiff's transport** (`skiff_net`, the layer the app uses): two heartbeats on one kept
  connection, the seeded file downloaded whole (with its speed, checked against the seeded CRC32), resumed from byte 1000 with the
  current ETag (206, the same bytes as the whole download) and with a stale one (the whole file
  again), and a request with the TLS clock forced back to 2000, which must fail with
  `SKIFF_ERR_NET_TLS_CLOCK` (108) before the real clock is put back;
- **Memory:** free system memory and heap use before and after the network modules load, after
  joining, at their worst while the requests run, and after unloading.

On a PSP:

1. Make sure a Network Settings profile can join your access point (Settings → Network Settings,
   [Wi-Fi guide](../guide/02-wifi.md)), and note its position in the list (the first is 1).
2. `scripts/dev.sh romm-lan` on the computer, so the PSP can reach the server.
3. PSP in USB mode: `scripts/memstick.sh install <mount>`. With a test server running, it writes
   `net-probe.ini` (the server's address, the profile (`SKIFF_NET_PROFILE`, default 1), and the
   seeded file, its CRC32 and the API token from `build/integration/romm.json`) and copies the test CA and client
   certificates next to the probe. The token only opens that throwaway server; uninstall removes it
   with the folder. Eject.
4. With the Wi-Fi switch on, run **Skiff network probe**; it returns to the XMB when done (under a
   minute).
5. USB mode: `scripts/memstick.sh results <mount>` → `SKIFF NET PROBE OK`. Each run also appends
   one line to `net-log.txt` (join time, TLS version and cipher, the median handshake times, the
   transport's download time, the lowest free system memory and the highest heap use).

The probe loads the network modules at 333 MHz, as the app does, and fails if the clock did not
change. A failed join or unload names the firmware call and its result. `net_psp` refuses to unload the
network modules while the access point is connected, and stops at the first layer that fails to
come down. Without ARK, as in PPSSPP, TLS cannot start: the
probe loads and unloads the network modules, checks that libcurl refuses to start, and ends with
`SKIFF NET PROBE NO ARK OK` (`scripts/dev.sh net-probe`, run in CI).

## Benchmark

`tests/hardware/bench.c` measures where a download's time goes on a PSP, against the
[integration server](#integration-server), and the settings the app can change. Its sections, in
order (each can be chosen with `sections=` in `bench.ini`):

- **latency:** right after joining Wi-Fi, five back-to-back TCP connects and one after each of 2, 5
  and 10 s of waiting, then heartbeats on one kept HTTPS connection after 0, 0.5, 2, 5 and 15 s of
  idle. A connect near 3 s (marked `SYN retried?`) points at a lost first packet, retried after the
  TCP stack's 3 s timeout; latency that grows with the idle gap points at Wi-Fi power save;
- **cpu:** CRC-32 (bitwise, table, zlib), MD5 and SHA-1 (the hashes RomM records per file), and
  ChaCha20-Poly1305 and AES-128-GCM decryption in 16 KB records (the TLS ciphers), in KB/s and
  cycles per byte. It also times the per-byte digest the network probe ran while it measured its
  download;
- **net:** the seeded file downloaded `runs=` times (default 3, median, min and max) for each of:
  curl buffer 16 to 512 KB; plain HTTP at 16 and 512 KB (only when the server publishes it on the
  LAN); `SO_RCVBUF` 32 and 64 KB (128 KB broke the network stack on a PSP-1000); TLS 1.3 and TLS 1.2, each forcing AES-128-GCM and
  ChaCha20-Poly1305. Speed counts from the first chunk of the body to the
  last (no TCP or TLS setup, no wait for the first byte). A thread at the lowest priority counts
  while the CPU is idle, so each download also reports how busy the CPU was over the same window: if TLS is the limit, HTTPS runs near 100% and gets
  faster at 333 MHz while plain HTTP does not. Every download is checked against the seeded size
  and CRC-32;
- **clock:** HTTPS and plain HTTP at 333 MHz. On a PSP-1000 the clock does not change while Wi-Fi
  is on (the call succeeds, the clock stays at 222 MHz), so set it with `clock_mhz=333`
  (`SKIFF_BENCH_CLOCK_MHZ`), which the network layer applies before its modules load, as in the
  app; if it is not 333 MHz the run fails rather than report 222 MHz results as 333. Without
  `clock_mhz` the benchmark keeps the clock it started with (222 MHz from the XMB), and a probe
  before joining reports whether the clock can change at all;
- **ms:** Memory Stick write and read-back speed with 16 to 512 KB blocks (16 MiB each, compared
  byte for byte, then deleted), then the download written to the Memory Stick in 128 KB blocks as
  it arrives, with the best curl buffer from **net**;
- **app:** the download through Skiff's own transport with its defaults, as the network probe
  measures it.

On a PSP (plugged in, so the battery does not change the run; a full run takes about 25 minutes):

1. On the computer:
   `SKIFF_LAN_PLAIN_HTTP=1 SKIFF_PAYLOAD_BYTES=4194304 scripts/dev.sh romm-lan` (a 4 MiB file, and
   plain HTTP for the comparison).
2. PSP in USB mode: `scripts/memstick.sh install <mount>`. It writes `bench.ini` (the network
   probe's settings, plus `runs=` and `sections=` from `SKIFF_BENCH_RUNS` and
   `SKIFF_BENCH_SECTIONS` when set) and copies the test CA. Eject.
3. With the Wi-Fi switch on, run **Skiff benchmark**. It prints an estimate before each section and
   keeps the PSP from sleeping; HOME → Quit stops it after the current download, and the run then
   ends with `SKIFF BENCH FAIL` (incomplete).
4. To tell power save from lost packets, change Settings → Power Save Settings → WLAN Power Save
   and run the **latency** and **net** sections again
   (`SKIFF_BENCH_SECTIONS=latency,net scripts/memstick.sh install <mount>`).
5. USB mode: `scripts/memstick.sh results <mount>` → `SKIFF BENCH OK`. Each measurement also
   appends one line to `bench-log.txt`, starting with what can change a result: the clock, the power
   source, the WLAN Power Save setting and the state the access point reports, signal strength and
   channel.

A download that fails, or bytes that do not match the seeded file, fail the run; a socket buffer
size the PSP refuses, cuts down or does not report back is reported and skipped. Without ARK, as in PPSSPP, TLS cannot start: the
benchmark loads and unloads the network modules, checks that libcurl refuses to start, runs the
CRC-32 and Memory Stick code on small sizes and ends with `SKIFF BENCH NO ARK OK`
(`scripts/dev.sh bench`, run in CI).

## Resume probe

`tests/hardware/resume_probe.c` runs Skiff's resumable downloads (`include/skiff/download.h`) on a
PSP, through the PSP storage (`sceIo`) and the app's transport, against the
[integration server](#integration-server), and interrupts them the ways a player does. Every
scenario downloads the seeded file next to the EBOOT and ends with RomM's CRC-32; `scenarios=`
picks them (default `all`, every one but speed):

- **restart:** the probe stops the download at 40% and resumes it on a new connection: 206 from
  the saved offset;
- **wifi:** at 20% the screen asks to turn the Wi-Fi switch off, then on again. The probe logs how
  long after the last byte the download noticed, rejoins the access point and resumes with 206;
- **suspend:** at 20% the screen asks to put the PSP to sleep and wake it. The probe logs the power
  events, what the attempt returned (a network error, or a file handle that stopped working, with
  the firmware's code), the CPU clock afterwards, and how the network came back;
- **home:** at 20% the screen asks to open the HOME menu for 10 s and go back. The download must
  finish; the longest pause between chunks shows whether it stopped meanwhile;
- **sleep:** back-to-back downloads with no input for `awake_s=` seconds (default 200): with Auto
  Sleep at its shortest, keep-awake (`scePowerTick`) must keep the PSP from sleeping;
- **speed** (only when named, `scenarios=speed`; about 20 minutes, nothing to do): where a
  download's time goes, each part measured alone in one session. First the Memory Stick alone: the
  file's size in the download's 128 KB writes, synced every 4 MiB, from a 64-byte-aligned buffer
  and from one 8 bytes off (where `malloc()` puts blocks; the probe logs where it put one), with
  the write time of each quarter of the file, then 16 MiB at a download's pace (one write every
  300 ms, the Memory Stick idle in between). Then the network alone, computing the CRC-32 and
  writing nothing, without and then with the download's stop and progress hooks. Last, three whole
  downloads: as the engine writes them, gathered into 1 MiB writes, and through a writer thread
  that writes while the download keeps receiving.
  Each line ends with the clock, power, signal and channel.

After any interruption the probe waits up to `wait_s=` seconds (default 60) for the Wi-Fi switch,
rejoins the profile, or reloads the network modules if rejoining fails, makes a new transport and
attempts again. Which path worked and how long it took is what `jobs/` will build its retry policy
on. A download an earlier run left unfinished (HOME → Quit, a power-off) is resumed first, as the
**relaunch** scenario, which tests the `.resume` file across launches.

On a PSP (plugged in; with every scenario it takes 15–25 minutes):

1. On the computer: `SKIFF_PAYLOAD_BYTES=67108864 scripts/dev.sh romm-lan` (a 64 MiB file, about
   2.5 minutes per download at 470 KB/s, long enough to act in).
2. On the PSP: Settings → Power Save Settings → Auto Sleep at its shortest.
3. PSP in USB mode: `scripts/memstick.sh install <mount>`. It writes `resume-probe.ini` (the network
   probe's settings, plus `scenarios=`, `wait_s=` and `awake_s=` from `SKIFF_RESUME_SCENARIOS`,
   `SKIFF_RESUME_WAIT_S` and `SKIFF_RESUME_AWAKE_S` when set) and copies the test CA. Eject.
4. With the Wi-Fi switch on, run **Skiff resume probe** and do what each `ACTION:` line asks.
5. USB mode: `scripts/memstick.sh results <mount>` → `SKIFF RESUME PROBE OK`. Each scenario appends
   one line to `resume-log.txt`: attempts, what stopped the first interrupted one and how soon, the
   recovery path and its time, the clock afterwards, where the last attempt resumed from and its
   status, the longest wait for a first byte, the longest pause between bytes and the speed. A
   second line times every Memory Stick call the download made (count, total, longest), so a slow
   download shows whether the time went to writes, syncs or the network.

Without ARK, as in PPSSPP, TLS cannot start: the probe checks the PSP storage on the emulated Memory
Stick (writes, sync, writing from an offset, read-back, rename never replacing a file, remove, the
errors for missing files) and that libcurl refuses to start, and ends with
`SKIFF RESUME PROBE NO ARK OK` (`scripts/dev.sh resume-probe`, run in CI).

## Jobs probe

`tests/hardware/jobs_probe.c` runs the download queue (`include/skiff/jobs.h`) on its real worker
thread (`src/platform/psp/jobs_psp.h`) while the main thread draws a frame every vertical blank with
the UI renderer, as the app will, against the [integration server](#integration-server). It queues
the seeded file next to the EBOOT and asks the player, on screen, to interrupt it: at 20% turn the
Wi-Fi switch off (then back on when asked), at 50% put the PSP to sleep and wake it. It measures
what `jobs/` was sized by guesswork: the worker's lowest free stack, the system memory left once
joined and while downloading, the speed with the UI drawing, and the longest gap between two
frames (the UI reads the queue every frame, and must not wait while the worker saves it). The
finished file is read back and checked against RomM's CRC-32. A job an earlier run left unfinished
(HOME → Quit) is still in the queue file and resumes first, which tests the queue across launches.

Speed depends on the day's Wi-Fi as much as on Skiff (the same download has taken 359 and 410
KB/s on two days with nothing drawn), so the probe does not judge it against a fixed number. A
session is two runs of one build: the first with `ui=0`, which draws nothing and sets the
baseline, then one with the UI drawing, which must keep at least 90% of that run's speed. The
second run finds the first in `jobs-log.txt`: the latest `ui=0` run that finished its download in
the last 2 hours.

On a PSP (plugged in; about 5 minutes per run):

1. On the computer: `SKIFF_PAYLOAD_BYTES=67108864 scripts/dev.sh romm-lan psp`.
2. PSP in USB mode: `SKIFF_JOBS_UI=0 scripts/memstick.sh install <mount>`. It writes
   `jobs-probe.ini` (the network probe's settings, plus `wait_s=` from `SKIFF_JOBS_WAIT_S`: how
   long a prompt waits for the player, default 60; and `ui=` from `SKIFF_JOBS_UI`: `0` draws
   nothing and only waits for each vertical blank, with the prompts on the debug screen) and copies
   the test CA. Eject.
3. With the Wi-Fi switch on, run **Skiff jobs probe** and do what each `ACTION:` line asks.
4. USB mode: `SKIFF_JOBS_UI=1 scripts/memstick.sh install <mount>` (the run log stays), eject, and
   run the probe again the same way.
5. USB mode: `scripts/memstick.sh results <mount>` → `SKIFF JOBS PROBE OK` for both runs: the file
   matches RomM's CRC-32, both interruptions recovered, the UI never went more than 100 ms between
   frames, the worker kept at least 8 KB of its stack free and stopped in time, and (second run
   only) the download kept at least 90% of the first run's speed. Speed here is the download's
   bytes over the time its attempts ran, without the time spent waiting for Wi-Fi or rejoining
   (`kb_s_attempts`).

   A frame gap is judged without the time the probe spent writing its own report (the app writes
   none; the list still shows it). A gap within 3 s of a suspend or resume event, before or after
   it, is not counted: on a PSP-1000 the power callback reached the probe 2.2 s after the frame
   that spans the sleep, so such a gap is listed as "excluded (suspend)" instead (`gaps_excluded`).

   Each run appends one line to `jobs-log.txt`: speed before the Wi-Fi test and at the end, how
   soon the runner noticed the switch and how long until bytes came again, the same after the
   suspend, the recovery steps, the lowest free stack, the lowest system memory (free and largest
   block), the longest frame gap, and `ui=`, the mean and longest drawing time per frame
   (`draw_ms_mean`, `draw_ms_max`), how many frame gaps went over 100 ms (`gaps_over`), how many
   attempts the download took, `kb_s_attempts`, `gaps_excluded` and the time of the run (`utc=`,
   seconds). Skiff's own log is `skiff.log` next to it. After the run `result.txt` also lists the
   clock and Wi-Fi state (signal, channel, power save) after joining, at the start of each later
   attempt and at the end; each attempt's bytes, time and speed; and each frame gap over 100 ms
   with where the main thread's time went: waiting on the queue's lock and its events, the probe's
   own reporting, drawing, and the vertical blank.

Without ARK, as in PPSSPP, TLS cannot start: the probe queues a job that fails on the worker thread
before any network I/O (`SKIFF_ERR_NET_NEEDS_ARK`), checks that the queue file on the emulated Memory
Stick and the log say so and that the thread stops, and ends with `SKIFF JOBS PROBE NO ARK OK`
(`scripts/dev.sh jobs-probe`, run in CI).

## Backlight probe

`tests/hardware/backlight_probe.c` (`skiff_backlight_probe`, hardware only: it waits for answers)
checks what Skiff can do about the backlight during a long download from user mode, before it does
it. The keep-awake tick resets only the auto-sleep timer, so the firmware already dims the screen
after a minute and turns it off at the player's Backlight Auto-Off setting; the plan is to shorten
that setting while a download runs (`sceImposeSetBacklightOffTime()`) and restore the player's own
setting afterwards. Nothing here reads the brightness (`sceDisplayGetBrightness()` is kernel-only in
pspsdk), so the person holding the PSP answers with Up (yes) or Down (no).

1. **First run** (`SKIFF BACKLIGHT PROBE PART 1 OK`), started on battery (on AC it asks you to
   unplug, and stops with nothing changed if you don't): records the player's off time, sets 30, 60
   and 120 s and reads each back (`set <v> -> <returned>, reads <v>`), then with 60 s (or 120 s if
   60 is refused) asks you to leave the PSP alone and press X once the screen has gone dark. It
   logs whether X reached the probe and asks whether the screen dimmed, went dark and lit again.
   On battery it then offers the same watch on AC power. It leaves the short setting on purpose
   and saves yours in `backlight-probe.state` next to the EBOOT.
2. **Then**: HOME → Quit, look at Settings → Power Save Settings → Backlight Auto-Off, turn the PSP
   off and on.
3. **Second run** (`SKIFF BACKLIGHT PROBE OK`): `setting lasted: yes|no` (whether the firmware kept
   the value run 1 left across the power cycle; `unknown` when that was yours already), then puts your
   setting back and removes the state file. Run it again whenever a first run ended early: it
   restores from the state file. If that file cannot be read, it stops with nothing changed: set
   Backlight Auto-Off by hand (run 1's `player's off time` line in `backlight-log.txt` has your
   value) and delete the file.

Read back with `scripts/memstick.sh results`: `result.txt` holds the last run, and
`backlight-log.txt` the lines of both runs. A line the log cannot keep fails the run.

## App smoke test

`skiff_app_smoke` is the app itself (`src/platform/psp/app_main.c`) built with `SKIFF_APP_SMOKE`,
never packaged. PPSSPPHeadless has no ARK, no `config.ini` and nobody at the buttons, so the app
must start (storage, the five mutexes, the font and renderer, `skiff.log`, the queue and
`installed.json`), reach the screen asking for the server address, draw it for 60 frames, run a
call on the browsing thread through the app's hooks and stop a second one with a cancel, open the
Saves screen (no server, so an empty list and why), draw a red square from a cover texture (RGB565) and find all 256 of its pixels red in the frame, and tear
down (the browsing thread too): it then ends with `SKIFF APP SMOKE OK`. It ends with `SKIFF APP SMOKE FAIL` when it
cannot start, stops on an error screen, has not reached that screen within 1800 frames, or leaves
something to the process exit. `scripts/dev.sh app-smoke` runs it, as CI does. Pairing, browsing
and downloads need a real PSP (see [The app on a PSP](#the-app-on-a-psp)).

## The app on a PSP

The app itself against the [integration server](#integration-server), with a library to browse
and games to download, pairing for real. The seed adds, with `SKIFF_LIBRARY_ROMS=<n>`
(`tests/integration/seed.py`): that many small numbered ROMs, so the list spans several pages; a
`.zip`, which the app lists but cannot install; a name with a control character, which it shows
with `?` and as not downloadable; and a name longer than a Memory Stick file name may be, which it
shortens for the file it downloads. Every third numbered ROM gets a synthetic PNG cover of its
own and Skiff Library 02 a JPEG one (shown as the placeholder: Skiff decodes PNG only). Beside them
stay the large seeded file (for the interruptions, with a PNG cover) and the small one with
reserved characters in its name (no cover: a RomM edit would rename it). The admin's favourites are
the large file, the first 30 numbered ROMs and the three odd names, plus a second favourites
collection with the next two numbered ROMs (RomM lists the union: 36 favourites, two pages). Its
"Skiff Shelf" collection holds both seeded files, the first 30 numbered ROMs and the three odd
names (35 games, two pages). The foreign ROM (`Skiff Foreign Game.iso`) is in RomM's `ps2`
platform, which the app never lists; I1 (below) sends it to the PSP.

The library also gets the **launch check** (`tests/hardware/launch_check.c`), so a game Skiff
downloaded can be launched from the XMB without any game file from outside the project: a tiny
program packed as a UMD disc image, once as an `.iso` and once as a `.cso`
(`tests/hardware/make_launch_disc.py`, which writes the CSO itself and checks it decompresses back
to the ISO). Launched, it reads a 256 KiB pattern file back from its disc, so the whole image must
read back through the custom firmware's ISO loader (and its CSO decompression), then shows `SKIFF
LAUNCH CHECK OK` and writes it to `result.txt` in Skiff's folder (its disc is read-only).
`scripts/dev.sh launch-check` boots both images in PPSSPPHeadless; CI does not, because building
the disc needs both the PSP build and the host image. The seed also compresses the ISO to `Skiff
Launch Check CHD.chd` with the rom-converto RomM ships, which the test server converts back to a
CSO when the PSP downloads it (C1, below).

1. On the computer: `SKIFF_PAYLOAD_BYTES=67108864 SKIFF_LIBRARY_ROMS=60 scripts/dev.sh psp
   launch-disc romm-lan` (the disc images must exist before the seed runs).
2. PSP in USB mode: `scripts/memstick.sh install <mount>`. Besides the EBOOTs, it writes the app's
   `config.ini` with only the test server's address, `ca_file = test-ca-bundle.pem` (the default
   `cacert.pem` plus the test CA, so the app parses as many certificates as it does by default), a
   custom header `X-Skiff-Test` with a random value, and `[log] level = debug`. With no
   `[auth]` token, the app pairs on its first launch. A `config.ini` written for the same test
   server (the same `romm-lan` run, recorded as a digest of its secrets) is kept, with its pairing
   and network; for any other, the previous server's queue, its partial downloads and
   `installed.json` go first, as when the server changes in the app's Settings (games stay). The
   CA file is rewritten either way, as each `romm-lan` makes a new test CA. Eject.
3. Run **Skiff**, pair it (approve the code in RomM's web UI, as the admin from
   `build/integration/romm.env`), browse, and download, interrupting downloads as the session's
   checklist asks. Launch **Skiff launch check** from Game → Memory Stick (the ISO loader lists it)
   once the app has downloaded it.
4. USB mode: `scripts/memstick.sh results <mount>`. For the app it prints `installed.json`,
   `queue.json`, the launch check's `result.txt` and `skiff.log`, and ends with the secrets check:
   neither the token pairing wrote nor the `X-Skiff-Test` value may appear in any file under
   `PSP/GAME/Skiff*` but `config.ini`. Everything it prints shows those values as `[redacted]`;
   a leak names the file and exits with 1.

`scripts/memstick.sh install` copies the debug EBOOTs (`build/psp`, built `-O0`): right for
behaviour, but work the CPU limits runs slower there, and S1's first timings were the debug app's.
Read timings from the release app: after `install`, run `scripts/dev.sh psp-release` and copy it
over the debug one, keeping the `config.ini` and CA file `install` wrote:

```bash
cp -X build/psp-release/pbp/skiff/EBOOT.PBP <mount>/PSP/GAME/Skiff/EBOOT.PBP
find <mount>/PSP -name '._*' -delete
```

macOS writes an AppleDouble file (`._<name>`) beside what it copies onto the FAT Memory Stick.
`scripts/memstick.sh` removes those in Skiff's folders; after copying anything else from macOS,
delete them as above. Skiff would collect one inside a save folder as part of the save.

At `[log] level = debug`, `skiff.log` also holds what the session measures: one `request:` line
per request the browsing thread makes (time, status, body bytes, new connections, TLS version and cipher,
heap afterwards; the first one on a new connection carries the handshake and the parsing of the
CA file), and a `stats:` line every 10 s (frames, mean and longest time between two frames, heap,
system memory free and its largest block, the download worker's and the browsing thread's lowest
free stack), and a
`slow frame:` line for each frame that took at least 33 ms, split into the app's update, drawing and
the wait for the screen, and a `cover:` line for each cover the details screen asked for: from the
Memory Stick cache or RomM, its bytes and size, the time to fetch and to decode it, and how the
cache read and write went.

**Details (A2).** In **Settings → Appearance → Game details**, select Classic. Open Skiff Test
Payload in the same library.

1. Check for the cover on the left and the title and facts beside it (2010, Puzzle, Simulator,
   Skiff Test Studio / Skiff Test Publishing). The size belongs in the status area at the bottom.
2. Scroll the description with Up and Down (one line) and L and R (one screen). The title,
   facts and status stay put. Each arrow appears only when more text lies in that direction.
   Check that the quotes, dash and ellipsis appear in plain ASCII without placeholder glyphs.
3. While scrolled down, use **Triangle → Layout** to cycle through Showcase, Compact and back
   to Classic. Each switch keeps the game and cover and returns to the first line. Check that
   Showcase puts the cover on the right and Compact wraps the description below the small cover.
4. Open Skiff Library 01 (no metadata). Check its title and size. Use
   **Triangle → File information** to verify the file name, size and free space when known.
   Back returns to the same game. Expect free space on the main screen only when it is known to be less than the
   game size and the file is missing or the primary action is Download.

Check `skiff.log` for unexpected `slow frame:` entries when opening details or scrolling.
Changing layouts rewraps the description. Scrolling reuses the wrapped lines.

**Covers (A2).** With the same library: open Skiff Library 01 (a PNG cover) and check it appears
beside the details without the text moving; Back, open it again (the `cover:` line says `cached`);
press Back while a cover loads; open Skiff Library 02 (JPEG) and a game without a cover (both keep
the grey placeholder and show no error); open covers while a 64 MiB download runs; quit, relaunch
and open Skiff Library 01 again (cached). Read back: `cover:` lines (decode time, bytes), `stats:`
(no frame over 16 ms while covers load, the browsing thread's lowest free stack at least 8 KB,
system memory unchanged) and `PSP/GAME/Skiff/covers/` (one `.cov` file per covered game seen, at
most 64). Games Skiff installed stay in `ms0:/ISO` after `scripts/memstick.sh
uninstall`. The seeded files are random bytes, so those with a disc extension (`.iso`) show as
Corrupted Data in the XMB; only the launch check's images are real discs.

**Favourites (A3).** With the same library (the seed marks 36 favourites in two collections; the
admin who approves the pairing owns them): press SELECT and check the title says Favourites with 36
games, scroll to the end (the second page loads as it comes on screen), open a favourite and press
Back (back on the favourites, same row), then SELECT again (every game). On the favourites, press
START and then Back straight away, while the header says "Checking favourites" (no error). On a
LAN the check takes 0.5–1.3 s and can end before Back lands; the unit tests cover Back during the
check, so a confirmation coming up first is no failure (Back there queues nothing). Press START
again and read the confirmation: 2
can't be installed (the `.zip` and the BEL name; the long name downloads under a shortened name),
34 to download, 64.3 MB in all; OK adds them ("Added 34 downloads"), in name order on the
Downloads screen. Press START once more while they download: games already in Downloads are left
out and nothing is queued twice. Quit and relaunch: the queue carries on. Read back: `slow frame:`
lines (none while the favourites are checked or queued), the `download all` lines
(counts and bytes) and `stats:` (longest frame at most 33 ms, the browsing thread's lowest free
stack at least 8 KB, system memory unchanged).

**Collections (A4).** With the same library, paired again with collections allowed (the approval
page's collections permission left ticked): press SELECT twice and check the title says
Collections with 4 collections: Skiff Empty Shelf (0 games), Skiff Shelf (35), Skiff Viewer Shelf
(1, the viewer's public one) and Skiff Smart Shelf (1); neither favourites collection nor the
viewer's private one is listed. Open Skiff Shelf: its name in the title, 35 games, the `.zip` and
the BEL name dimmed, the second page loading as it comes on screen. Open a game and press Back
(back on the shelf, same row), then Back again (the collections list, on Skiff Shelf). Open Skiff
Empty Shelf ("There are no PSP games in this collection"), Back, and SELECT (every game). In Skiff
Shelf, press START: "Checking the collection" in the header, then "Download … games from Skiff
Shelf" with 2 that can't be installed (on a stick fresh from A3's clean-up, 33 to download; after
A3's downloads, those games count as already installed or in Downloads); Back queues nothing. Then pair again with the collections
permission unticked: the Collections list says to pair again, with Pair again on ✕/○, and nothing
is requested. Read back: the `collections:` lines (count, or the error) and the `library:` lines,
no `slow frame:` line while the list loads, and `stats:` as in A3.

**Save sync (S1).** Real saves are at stake, so **first back up the whole `PSP/SAVEDATA/` and
Skiff's folder** (`PSP/GAME/Skiff/`) to a dated folder on your computer, outside the repository
(`cp -RX` on macOS), and say so before going on. Prepare as above with `SKIFF_LIBRARY_ROMS=60 scripts/dev.sh psp
launch-disc romm-lan` (the seed adds the synthetic save disc, save ID `SKIF00002`), then copy your
own game's ISO into the test RomM's library for the session only (`docker compose cp` into
`romm:/romm/library/roms/psp/`, never committed) and rescan the platform in RomM's web UI; its
details in RomM must show a save ID (`save_target`). Download that game with Skiff, so Skiff knows
which ROM its saves belong to (a game Skiff did not install, and that RomM holds no save for yet,
is synced from its details with Sync save instead). `scripts/memstick.sh install` writes
`[log] level = debug`; for S1.8's timings, copy the release app over the debug one (above).

For S1.6 make a large synthetic save: a folder `PSP/SAVEDATA/SKIF00002DATA00/` holding an 8 MB file
of random bytes (no `PARAM.SFO`; the XMB shows it as Corrupted Data, which is expected). S1.7
replaces it with 64 smaller files.

```bash
mkdir -p <mount>/PSP/SAVEDATA/SKIF00002DATA00
head -c 8388608 /dev/urandom > <mount>/PSP/SAVEDATA/SKIF00002DATA00/DATA.BIN
find <mount>/PSP -name '._*' -delete
```

PPSSPP's Memory Stick (`<PPSSPP folder>` below) is a folder on the computer: `~/.config/ppsspp/` on
macOS (Homebrew's `ppsspp` 1.20.4 included) and Linux, `memstick` next to the program on Windows
([PPSSPP's docs](https://www.ppsspp.org/docs/troubleshooting/my-saves-wont-load/)); its saves are in
`PSP/SAVEDATA/` there. S1.4 and S1.5 upload a save from PPSSPP's side as Argosy does (emulator
`ppsspp`, slot `autosave`): through Argosy itself, or from the computer with the test server's
token, which has the save scopes. Zip the game's folders from PPSSPP's `PSP/SAVEDATA/` (folder
entries and compression are fine: Skiff reads Argosy's deflated units) and post it as RomM's
`saveFile` part; `<ROM id>` is the number in the game's address in RomM's web UI, `<LAN IP>` the
address the PSP uses:

```bash
export SKIFF_TOKEN="$(jq -r .token build/integration/romm.json)"
rm -f /tmp/ppsspp-save.zip  # zip -r would add to an older archive
(cd "<PPSSPP folder>/PSP/SAVEDATA" && zip -r /tmp/ppsspp-save.zip <game ID>* -x '*.DS_Store' '*/._*')
curl -sS --cacert build/integration/certs/ca.crt -H "Authorization: Bearer $SKIFF_TOKEN" \
  -F "saveFile=@/tmp/ppsspp-save.zip;filename=<game ID>.zip;type=application/zip" \
  "https://<LAN IP>:8443/api/saves?rom_id=<ROM id>&emulator=ppsspp&slot=autosave"
```

Use only a disposable save, on the test RomM. Before S1.4, download any `ppsspp` save already in
that ROM's `autosave` slot from RomM's web UI, so nothing is lost. Without a `device_id` RomM
applies no upload guard (the 409 for a device that has not synced the slot's newest save), as for a
client that does not register itself.

S1.4 and S1.5 need saves that differ, not a game session for each. On the PSP, restore an older
backup (Settings → Saves → the game → △ Backups): a restored save that differs from the one last
synced counts as changed on this PSP. On RomM's side, upload a variant with the recipe above:
PPSSPP's save, or the game's folders copied with one small file added (such as `SKIFTEST.TXT`),
which changes the save's hash.

1. S1.1: Settings → Pair again, approve with every permission ticked. Pass: `config.ini`'s
   `[auth] scopes` lists `assets.read`, `assets.write`, `devices.read` and `devices.write`; the
   queue and the installed games are still there; Settings → Saves shows a list, not "Pair again".
2. S1.2: play your game, save, quit to the XMB and launch Skiff. Pass: the header says "Checking
   saves..." after the library loads, then "Saves: 1 synced, 0 need you"; RomM's web UI shows
   `<ID> [date].zip` in slot `autosave` with emulator `psp_console`.
3. S1.3: in PPSSPP (phone or computer), load that save (through Argosy, or by unzipping the unit
   into its `PSP/SAVEDATA/`). Pass: the game loads it (PSP → PPSSPP).
4. S1.4: save in PPSSPP, upload it to the same ROM as `ppsspp` in slot `autosave` (Argosy, or
   the recipe above), launch Skiff. Pass: the launch check downloads it ("Saves: 1 synced"),
   Settings → Saves → the game → △ Backups lists Backup 1, and the game on the PSP loads the save
   (PPSSPP → PSP, PPSSPP's `EncryptSave` at its default).
5. S1.5: change the save on the PSP (or restore an older backup), upload another from PPSSPP's side
   (or a variant), launch Skiff. Pass: "1 need you"; once that note is gone the library's footer
   still shows △ Settings (1), and Settings' Saves row "1 needs you" in amber; on the Saves screen
   the game is first, its state in amber; ✕ Sync opens the choice with the game in the header, both
   sides' dates and times in aligned columns with the device RomM's save came from, and each
   button's symbol (✕/○ as the console's confirm button is set) beside what it does, all within the
   screen in English and Spanish; □ Use RomM's restores it and the backup is listed. Repeat and
   choose ✕ Keep this PSP's: RomM's history keeps the other save, and the count is gone from
   Settings. A game with a long name shows "Synced: <name>..." in the header, the name cut, never
   the action.
6. S1.6: open Skiff Save Disc's details in the library (its line says what Skiff knows of its
   save) and press □ Sync save, then turn the Wi-Fi switch off while "Syncing" shows. Pass: an
   error (111 or 103) and no save in RomM for the disc; switch on, □ Sync save again: it uploads,
   and the disc is now on the Saves screen.
7. S1.7: replace the disc's save with 64 files of 128 KiB (8.3 names), so that step 5 of a restore
   (replacing the live folder, file by file) lasts long enough to sleep in, and launch Skiff: the
   launch check uploads it.

   ```bash
   rm -f <mount>/PSP/SAVEDATA/SKIF00002DATA00/*
   for i in $(seq -w 0 63); do
     head -c 131072 /dev/urandom > "<mount>/PSP/SAVEDATA/SKIF00002DATA00/DATA$i.BIN"
   done
   find <mount>/PSP -name '._*' -delete
   ```

   Then delete `SKIF00002DATA00` (XMB, or USB), launch Skiff: "Deleted on this PSP"; ✕ Sync, then
   ✕ Download again, and put the PSP to sleep; wake it. Do this twice, deleting the folder again in
   between: once while the download runs, and once in step 5, about 45 s after ✕ Download again
   with the release app (the download took 25–32 s there and the restore 14–18 s, about half of
   it step 5; the first run's `save:` download line gives both times, to adjust by). Pass, for
   both: no 302, 402 or 102 on screen. After the sleep in the download: "Connecting" shows, the
   Wi-Fi is joined again and the download runs again by itself, back on the Saves screen with
   "Synced"; skiff.log has "woke from a suspend", "taken as SKIFF_ERR_NET_CONNECTION_LOST" and
   "lost to a suspend, again after joining the Wi-Fi", and no "session ... closed" line between
   the cut download and the rejoin's heartbeat. The retried transfer's first request comes only
   after the join ends (seconds after `joining connection 1`, never tens of ms). After the sleep
   in step 5: the restore is finished from its journal (308), either at once (`restore settled`
   right after the wake), or by `saves: settle 1 of 3` (more if the Memory Stick was slow to come
   back), or by the next launch, which says so. Finished within the session, the downloaded unit
   is gone from `PSP/GAME/Skiff/saves-work/` and the transfer run again finds the save in sync.
   Either way all 64 files match RomM's unit (download it from RomM's web UI, unzip it and
   `diff -r` it against the folder). Then put the PSP to sleep on the Saves screen, wake it and ✕ Sync: it
   joins the Wi-Fi first, with no 102.
8. S1.8: read back. Pass: `save:` lines with hash, upload, download and restore times (from the
   release app); `stats:` with no frame over 33 ms while saves sync, the browsing thread's lowest
   free stack at least 8 KB and system memory free unchanged (84 KB); no token or header value in
   any file but `config.ini` (`scripts/memstick.sh results` checks).

Afterwards restore the Memory Stick from the backup (`cp -RX`, then check for `._` files), with the
synthetic `SKIF00002…` folders removed. B5 can run in the same session.

**Backlight (B5).** On battery, with Settings → Power Save Settings → Backlight Auto-Off at 2, 5
or 10 minutes: queue the 64 MiB file, open Downloads and put the PSP down. About a minute later the
screen goes dark while the download carries on. Press □ (Cancel download): the screen lights and
nothing else happens (no cancel question opens). Once the queue is done, press a button and leave the PSP for
two minutes: the screen stays lit, on the player's time again. Queue a game again and quit (HOME →
Quit) while it downloads: Backlight Auto-Off still shows the player's setting. With Backlight
Auto-Off set to Off, a download never darkens the screen. Read back: the `backlight:` lines in
`skiff.log` (60 s while downloading, the player's time when done and at quit, and each press that
only lit the screen).

**Install on device (I1).** Games sent from RomM's web UI
([Architecture](architecture.md#the-app)). The session changes Skiff's queue, `installed.json` and
`config.ini`, so **first back up Skiff's folder** (`PSP/GAME/Skiff/`) to a dated folder on your
computer, outside the repository (`cp -RX` on macOS). Prepare as above with
`SKIFF_PAYLOAD_BYTES=67108864 SKIFF_LIBRARY_ROMS=60 scripts/dev.sh psp romm-lan` (the 64 MiB
payload is I1.5's download; the seed adds the foreign ROM, `Skiff Foreign Game.iso`, by default)
and `scripts/memstick.sh install`, which writes `[log] level = debug`. Pair with every permission
ticked, the device permissions included: Settings → Games from RomM says On. Download one numbered
ROM before I1.4, which sends it again as an installed game. Send from RomM's web UI in a phone or
computer browser, signed in as the admin who approves the pairing (`build/integration/romm.env`).
For I1.5's and I1.8's timings, copy the release app over the debug one (above).

| # | Step | Pass criteria |
|---|---|---|
| I1.1 | Launch Skiff; in RomM open a PSP game → Install on device | "Skiff on PSP" is listed **online** |
| I1.2 | Tick it while Skiff shows the library | on the next claim, about 10 s: header "From RomM: 1 added to Downloads", Downloads lists it, RomM says "Added to downloads" and notifies |
| I1.3 | Quit Skiff; send two games; launch | both added right after connecting, before "Checking saves..." |
| I1.4 | Send the foreign ROM, the `.zip` ROM and an installed game | RomM: two "Failed" with the PSP's reason (Spanish when the PSP is Spanish), one "Already installed" |
| I1.5 | Send while a 64 MiB download runs | the send is queued and the download goes on; its speed from its `jobs:` start and done lines (the log has no speed per claim) near that of other runs from the same spot; no frame > 16 ms beyond today's |
| I1.6 | Wi-Fi switch off 2 min with nothing downloading, on; then sleep and wake | no error screen; the PSP goes offline in RomM; the next request the player makes rejoins and the next claim follows |
| I1.6b | Wi-Fi switch off 1 min **while downloading** and leave the PSP on Downloads; switch on | the worker rejoins (`rejoin profile` line) and the next claim follows, about 10 s later, without a press; a send made meanwhile lands |
| I1.7 | Settings → Games from RomM → Off; quit and relaunch | RomM no longer lists the PSP; one `remote_install false` per connection (`send: RomM sends no more games to this PSP`), no claims in the log |
| I1.8 | Read back | `send` lines (per-send outcome, claim ms for non-empty claims), `stats:`; browse stack ≥ 8 KB free; system memory 84 KB |

While the switch is on and Skiff sits idle, the empty claim shows as a `request:` line about every
10 s and nothing else: an empty claim logs no `send` line. A claim that brought sends logs
`send: claim of N in M ms: ...`, and each send `send <first 8 characters of its id>: rom <id> ->
<done|already_installed|failed|left taken> (<why>)`. `scripts/memstick.sh results` also checks that
neither the token pairing wrote nor the `X-Skiff-Test` value appears in any file under
`PSP/GAME/Skiff*` but `config.ini` (and its temporary copies).

Afterwards restore Skiff's folder from the backup (`cp -RX`, then check for `._` files).

**Games RomM converts (C1).** PSP games stored as CHD, which RomM converts to CSO as the PSP
downloads them ([Architecture](architecture.md#installers-the-platform-plugin-seam)). The test
server converts downloads (`compose.yaml`, `config.yml`), and its library holds three CHDs: `Skiff
Launch Check CHD.chd`, made from the launch check's ISO, so the CSO rom-converto makes is launched
for real; and the synthetic `Skiff Convert Disc.chd` and `Skiff Convert Slow.chd` (64 KiB, not
bootable), whose conversion `rom-converto-delay.sh` holds back 20 s, so the "converting" line shows.
**First back up Skiff's folder** as for I1. Prepare with `SKIFF_LIBRARY_ROMS=60 scripts/dev.sh psp
launch-disc romm-lan` and `scripts/memstick.sh install`.

| # | Step | Pass criteria |
|---|---|---|
| C1.1 | Open Skiff Launch Check CHD's details | "Downloads as CSO: RomM converts it first", and Download offered |
| C1.2 | Download it | it downloads as `ISO/Skiff Launch Check CHD.cso`; the log has `RomM converted it to cso, <n> bytes`; the row says Installed |
| C1.3 | XMB → Game → Memory Stick → launch it | `SKIFF LAUNCH CHECK OK`, also in `result.txt` in Skiff's folder: ARK reads the whole CSO |
| C1.4 | Quit, launch Skiff, open the library | the launch check CHD still says Installed, not Changed in RomM |
| C1.5 | Download Skiff Convert Slow; watch Downloads | from the start, "RomM is converting it to CSO" over an empty bar; about 15 s later "Asking RomM again in 30 s" under it; the next ask brings the CSO and its byte counts; the screen stays lit or dims as for any download, the PSP does not sleep |
| C1.6 | Empty RomM's conversion cache (`scripts/dev.sh romm-check` does), delete the slow CSO, download Skiff Convert Slow again and cancel it on the "converting" line | cancelled at once; no `.part` file left in `ISO/` |
| C1.7 | Again with the cache emptied: start Skiff Convert Slow, sleep the PSP on the "converting" line, wake after 10 s | the log has `rejoin` before the next ask; the CSO arrives |
| C1.8 | Read back | `jobs:` lines (`RomM is converting it to cso`, `RomM converted it to cso`), no error screens; `scripts/memstick.sh results` |

Afterwards restore Skiff's folder from the backup, and delete the three `.cso` files from `ISO/`.

**Emulated systems (R1).** NES, SNES, Game Boy, Game Boy Color and Game Boy Advance games into
`ROMS/<slug>` ([Adding a platform](adding-a-platform.md)), played in a PSP emulator. The test
server holds no playable cartridges (fixtures are synthetic): use a RomM whose `nes`, `snes`, `gb`,
`gbc` and `gba` platforms hold one homebrew or own game each, some of them zipped, plus one
`.7z` and one game of several files. Install one candidate emulator per system on the Memory Stick
first; the run picks the guide's recommendation. **First back up Skiff's folder** as for I1.

| # | Step | Pass criteria |
|---|---|---|
| R1.1 | Open the library; press right until the last system | the title steps through each system RomM has (`< Library (NES) >` …, an arrow only toward a side with another), skipping those it lacks; left walks back to `Library (PSP) >` |
| R1.2 | Download one game per system from its details, zipped where RomM keeps it so | each lands as `ROMS/<slug>/<file>` (a zip's game under the zip's name with the system's extension); the row says Installed; the log's `queue ROM` line names `roms:/<slug>/…`, and a zip's job logs `unpacked <n> bytes from a <m>-byte archive in <t> ms` (note the time for the largest game); no `.zip` or `.unpack` is left |
| R1.3 | Open the game of several files, and one in a `.7z` | greyed out; their details say why (a folder of several files; the kind of file) |
| R1.4 | Send a GBA game from RomM's web UI (Install on device) while the library lists PSP | RomM shows it done; it lands in `ROMS/gba/` |
| R1.5 | Cancel a download of each kind halfway | no `.part` file left; `ROMS/<slug>/` stays |
| R1.6 | In each emulator, browse to `ROMS/<slug>` and start the game | it plays at full speed on a PSP-1000 |
| R1.7 | Delete one cartridge on a computer, launch Skiff | its row is no longer Installed |
| R1.8 | Read back | no error screens; `scripts/memstick.sh results` |

Record the emulator chosen per system in [Hardware findings](hardware-findings.md) and the
[guide](../guide/08-retro-games.md).

## UI prototype

`tests/prototype/ui_proto.c` checks the UI stack chosen in
[Architecture](architecture.md#ui-gu--intrafont). Skiff's renderer (`src/platform/psp/ui_psp.h`)
draws a scrolling 20-item list (14 rows on screen, one title cut to fit), a progress bar, and the
header and footer with button symbols. It uses intraFont with the firmware's Latin font and its
Japanese font as fallback. The on-screen keyboard and the network picker open from the render loop,
run by the app's dialog module (`src/platform/psp/dialog_psp.h`).
It links the app's module info, so its memory figures are the app's.

On a PSP:

1. Run **Skiff UI prototype** and press a button within 10 seconds (otherwise it exits on its
   own, as described below). Check that the title, the Japanese line and the first row (accented
   Latin: `café, señor`) render, that the second row ends in `...`, that Up/Down move the
   highlight and L/R page through the list (the scroll bar on the right follows), and that the
   footer shows a green triangle, a pink square and the L, R and START hints.
2. Triangle opens the keyboard: type at least one character and confirm (cancelling fails the
   run). The text appears top right.
3. Square loads the network modules and opens the network picker: pick a connection that works
   and let it connect (cancelling or a failed connection fails the run). The IP address appears top
   right. Once the picker has closed, the prototype finds the Network Settings profile the
   connection uses by its name (logged as `network: connection uses profile N (name)`), as the app
   will remember it, then drops the connection, waits until it is gone, and unloads the modules.
4. HOME → Quit (or START) ends the run.

Each step is written to `result.txt` as it happens (dialog opened, shown, closed; any failing
`sceUtility*` call with its code; connection, disconnection and unloading), so a failed run says
where it stopped. The summary at the end has: font load times; heap used by the Latin font alone
and by both; the first
frame read back (drawn pixels in a Latin and a Japanese-only line, both must be above zero); frame
time for the whole screen (mean, max, frames over the 16.7 ms budget); each dialog's outcome; and system memory
before the network modules load, after they load and after they unload, with how much the
unloading gave back (reported, not judged).

It ends with `SKIFF UI PROTO OK` only if: both fonts rendered; the keyboard was shown, and text
was typed and confirmed; the picker was shown and connected (an IP address was obtained) through a
profile found by its name; the connection was dropped and the modules unloaded; and no dialog call failed or timed out (a dialog
left open for 5 minutes is closed and fails) and no controller read failed. Otherwise it ends with
`SKIFF UI PROTO FAIL`.

With no button pressed for 10 seconds of system time it exits on its own, checking only the fonts
and the frames, and ends with `SKIFF UI PROTO HEADLESS OK`/`FAIL`. That is what CI runs
(`scripts/dev.sh ui-proto`); the 10 seconds stay well inside the emulator script's 30-second limit.
Switches (HOLD, Wi-Fi) and HOME do not count as a button press.

## Test data rules

Homebrew, public domain or synthetic only. No commercial games, BIOS files, real saves, tokens or
keys, ever.
