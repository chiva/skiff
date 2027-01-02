# Skiff: notes for agents and contributors

Skiff is a RomM client that runs on real PSP hardware (C11, pspdev toolchain). Read
`CONTRIBUTING.md` for the human workflow; this file holds the facts an agent needs to work safely.

## Pushing

Never push or open a PR unless the maintainer explicitly asks for it.

## Commands

All builds and checks run in containers. Docker is the only prerequisite.

| Task | Command |
|---|---|
| Host unit tests (gcc + clang) | `scripts/dev.sh test` → `build/host-{gcc,clang}/` |
| ASan + UBSan (gcc + clang) | `scripts/dev.sh asan` |
| Coverage (85% floor) | `scripts/dev.sh coverage` |
| clang-tidy + cppcheck | `scripts/dev.sh lint` |
| Save units against argosy-sigil (pinned, test-only) | `scripts/dev.sh sigil-check` → `build/sigil-check/` |
| PSP EBOOTs | `scripts/dev.sh psp` → `build/psp/pbp/{skiff,skiff_selftest,skiff_tls_probe,skiff_kirk_probe,skiff_ui_proto,skiff_net_probe,skiff_bench,skiff_resume_probe,skiff_jobs_probe,skiff_backlight_probe,skiff_app_smoke,skiff_launch_check}/EBOOT.PBP` |
| Emulator self-test | `scripts/dev.sh selftest` (after `psp`) |
| TLS toolchain probe | `scripts/dev.sh tls-probe` (after `psp`) |
| KIRK probe without ARK (TLS must refuse) | `scripts/dev.sh kirk-probe` (after `psp`) |
| UI prototype, headless (fonts and frames) | `scripts/dev.sh ui-proto` (after `psp`) |
| App smoke test, headless (boots to the first screen) | `scripts/dev.sh app-smoke` (after `psp`) |
| Launch check disc images (.iso, .cso) for the app's hardware session, and booting them headless | `scripts/dev.sh launch-disc launch-check` (after `psp`) |
| Network probe without ARK (modules load, TLS must refuse) | `scripts/dev.sh net-probe` (after `psp`) |
| Benchmark without ARK (TLS must refuse, CRC-32 and Memory Stick code runs) | `scripts/dev.sh bench` (after `psp`) |
| Resume probe without ARK (PSP storage works, TLS must refuse) | `scripts/dev.sh resume-probe` (after `psp`) |
| Jobs probe without ARK (worker thread runs a job that fails before the network) | `scripts/dev.sh jobs-probe` (after `psp`) |
| Test RomM behind TLS/mTLS (Docker Compose) | `scripts/dev.sh romm-up` (or `romm-lan` for a PSP; `SKIFF_LIBRARY_ROMS=<n>` seeds the app's hardware library), `romm-check`, `romm-down` → `build/integration/` |
| Host transport and resumable downloads against the test RomM | `scripts/dev.sh romm-test` (after `romm-up`) |
| Re-record the fake transport's RomM fixtures | `scripts/dev.sh romm-record` → `tests/fixtures/romm/` (review before committing) |
| Release zip | `scripts/dev.sh package` → `dist/` |
| Icon PNGs from `assets/brand/` SVGs | `scripts/dev.sh icons` → `assets/{psp,github}/` (commit them) |
| Hardware tier without PSPLINK | `scripts/memstick.sh install\|results\|uninstall <mount>` (host only, no Docker) |
| Verify and pin a TLS library bump (on Renovate's branch) | `scripts/bump-tls.sh [curl] [mbedtls]` (host only; commits, never pushes) |

`scripts/dev.sh` accepts several commands: `scripts/dev.sh test asan lint psp selftest tls-probe kirk-probe`.
CI runs these same commands, so the compiler matrix lives only in `HOST_COMPILERS` in `dev.sh`.
PSP builds use the `skiff-toolchain` image (`docker/toolchain.Dockerfile`): pspdev, pinned as
`tag@digest`, plus Mbed TLS 4.1 LTS and curl pinned by SHA256, and Nayuki's QR Code generator
(pairing address, `docker/qrcodegen/build-qrcodegen.sh`), also built into the host image. Covers
use pspdev's libpng 1.6.53; the host image builds the same release, pinned by SHA256. The host
image builds the same TLS stack from the same script (`docker/toolchain/build-tls.sh`), so versions
and checksums live there.
The toolchain image also holds the CA bundle the app trusts by default (Mozilla's `cacert.pem`,
date and SHA256 in `docker/ca-bundle/fetch-ca-bundle.sh`); PSP builds copy it next to the app's
EBOOT, and the release zip ships it.
CI job names are required status checks in the `main` ruleset: add steps or jobs, never rename
existing ones.

## Layout rules

- `include/skiff/` public headers; `src/core/` and every other `src/` layer except `src/platform/`
  must compile and be unit-tested on the host.
- `src/platform/host/` holds what host test binaries need in place of the PSP's platform code (the
  Mbed TLS link-time contracts); it is never linked into an EBOOT.
- `src/platform/psp/` is the only place allowed to include `psp*.h` or call `sce*`. The network
  stack (CPU clock, modules, access point, teardown) lives in `src/platform/psp/net_psp.c`; unload
  it only after a confirmed disconnect, never under a pending join or an open network picker. The
  system dialogs (keyboard, network picker) run through `src/platform/psp/dialog_psp.c`.
- Errors: return `skiff_err` from `include/skiff/error.h`. Add codes to `SKIFF_ERROR_TABLE` at the end
  of their group; never renumber (codes appear in user bug reports).
- The self-test (`src/core/selftest.c`) runs on host, emulator and hardware. Each new layer adds
  its checks there.

## PSP toolchain gotchas

- pspdev images are amd64 only; on Apple Silicon they run under emulation (slow but correct).
- The toolchain adds SDK headers with `-I`; `cmake/SkiffPsp.cmake` re-adds them with `-isystem` so
  `-Wpedantic -Werror` applies only to our code.
- `module_info.c` must be linked as an OBJECT library. In a static archive nothing references it
  and the linker drops it ("no sceModuleInfo section found").
- `create_pbp_file` writes to `build/<preset>/pbp/<target>/`; its OUTPUT_DIR must not equal the
  executable's path.
- PARAM.SFO versions are `XX.YY`; the patch number is shown in-app only.
- The `psp` preset is a debug build (`-O0`), and `scripts/memstick.sh` installs it: time code paths
  on hardware with that in mind. `src/saves/md5.c` is built `-O2` there too (`cmake/SkiffPsp.cmake`).
- `create_pbp_file` defaults to `MEMSIZE=2` (limited memory); `cmake/SkiffPsp.cmake` passes
  `MEMSIZE 1` so 64 MB models get their full RAM.
- PPSSPPHeadless (2.0) writes a program's stdout to its own stdout and its log (`-l`) to stderr;
  1.x printed the program's output only inside the log, prefixed `I stdout: `. It backs the emulated
  PSP's memory with a file in `/dev/shm`, more than Docker's default 64 MB: run its image with
  `--shm-size` (`PPSSPP_SHM_SIZE` in `scripts/dev.sh`, the emulator job's env in CI), or it dies at
  random with a Bus error (`run_eboot.sh` refuses to start instead).
- Check EBOOTs report through `src/platform/psp/report.h` (stdout, screen, and `result.txt` next to
  the EBOOT, found from `argv[0]`); a new check EBOOT should use it too.
- Every package linked into the app's EBOOT goes in `scripts/psp-packages.txt` so its licence ships
  (`mbedtls` and `curl` too: the toolchain image installs their licences where
  `psp-create-license-directory` looks).
- Mbed TLS's config lives in its installed headers (`docker/toolchain/configure-mbedtls.sh`); never
  pass `MBEDTLS_*CONFIG_FILE` defines to a consumer, or Skiff and libcurl disagree on struct layouts.
  It is built thread-safe (`MBEDTLS_THREADING_C` over pthread-embedded): the app's UI thread and its
  download worker both use TLS. Never turn that off.
- psp-gcc links `psputility`, `psprtc`, `pspnet_inet` and `pspnet_resolver` after everything else.
  Do not list them in `target_link_libraries`: a stub library linked twice splits its import stubs
  and psp-fixup-imports warns "stubs out of order" (the EBOOT may then not run).
- intraFont turns `GU_DEPTH_TEST` back on after every print. Geometry drawn after text must disable
  it first, or real hardware discards it against the uncleared depth buffer while PPSSPP draws it
  (seen in the UI prototype: invisible highlight and dialog backdrop). Write vertices from
  `sceGuGetMemory` back from the data cache (`sceKernelDcacheWritebackRange`) before drawing, as
  intraFont does.
- An EBOOT linking Mbed TLS must provide `mbedtls_platform_get_entropy()` and `mbedtls_ms_time()`
  (link-time contracts, see `docs/development/toolchain.md`), and link `skiff_psp_tls`, whose
  constructor gives Mbed TLS the real-time clock for certificate dates.
- newlib's `off_t` is 32 bits on the PSP and it has no `fseeko64` or `ftruncate`: stdio cannot
  place a file position past 2 GiB. File I/O for downloads goes through the storage seam
  (`include/skiff/storage.h`), whose PSP implementation (`src/platform/psp/storage_psp.c`) uses
  `sceIo` with 64-bit offsets. `sceIoSync` flushes a whole device (`"ms0:"`), as libcglue's
  `fsync()` does.
- A suspend invalidates files open on the Memory Stick: writes after waking fail, silently with
  stdio. Open files per job step (the download engine opens and closes them per attempt) and reopen
  on a write error, as `src/platform/psp/report.c` does.
- After a suspend the access point can still read as joined (`GOT_IP`) although the connection is
  gone: a connection joined before the last suspend is never taken as standing
  (`skiff_psp_net.joined_suspends`, set by every caller that joins).
- `time()` on the PSP returns only the time of day (the date is lost). Never use it for anything
  date-related: read `sceRtcGetCurrentTick` (UTC) instead.
- ARK custom firmware functions are imported through hand-written stubs in
  `src/platform/psp/ark_sysctrl.S` (pspsdk ships none). A NID is the first four bytes of SHA-1 of the
  function name, read little-endian; an unlinked import returns `0x8002013A`, whether its library
  is missing or only that function is. `sctrlHENGetVersion()` shows that some SystemCtrlForUser is
  loaded (PPSSPP 2.0 emulates ARK-4's), not that ARK-only functions such as `sctrlKernelRand()` are:
  `kirk_entropy.c` checks that one is linked before trusting it.
- `scripts/dev.sh` works from git worktrees (it mounts the main repository's `.git` read-only in the
  containers). Parallel sessions should each work in their own worktree, never switch branches in
  a shared checkout.
- On Apple Silicon the host image runs arm64, where `char` is unsigned; CI (amd64) and the PSP
  (MIPS) have signed `char`. clang-tidy's narrowing checks can therefore pass locally and fail in
  CI: convert `int` back to `char` with an explicit cast, not through a ternary or return.
- "Clock skew detected" warnings from make in containers come from the Docker VM's clock and are
  harmless.

## Security invariants

- TLS entropy comes only from Skiff's `mbedtls_platform_get_entropy()`, which must return full
  entropy or `PSA_ERROR_INSUFFICIENT_ENTROPY` (never a weaker credit), and connections then fail
  with the reason from `skiff_psp_entropy_status()`: `SKIFF_ERR_NET_NEEDS_ARK` or
  `SKIFF_ERR_NET_ENTROPY`. Never re-enable `MBEDTLS_PSA_BUILTIN_GET_ENTROPY` or
  `MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG`, and never implement the hook with `getentropy()`, `rand()` or
  the clock. A PSP test EBOOT may stub it only with a stub that refuses. The real hook is
  `src/platform/psp/kirk_entropy.c` (KIRK through ARK); it has no fallback, so without ARK
  networking refuses to start. The one exception is host test binaries: `src/platform/host/`
  implements the hook with the operating system's `getrandom()`, a sound source there (the ban on
  `getentropy()` and the clock is about the PSP SDK). Never link it into an EBOOT.
- Never log tokens, keys or full request headers.
- Paths built from RomM data must be sanitised before touching the Memory Stick.

## Documentation

When changing a screen, controls or behaviour, check the relevant player guide and screenshots
in `docs/guide/`, the design in `docs/development/architecture.md` and the hardware checks in
`docs/development/testing.md`. Update affected instructions and expected results in the same PR.
Keep historical measurements tied to the build that produced them.

## Tests and data

Fixtures must be homebrew, public domain or synthetic. Never add commercial ROMs, BIOS files,
real saves, or credentials. Hardware-tier steps are in `docs/development/testing.md`.
