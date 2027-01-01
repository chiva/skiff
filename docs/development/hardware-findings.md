# Hardware findings

Phase 1 measured, on a real PSP, what an emulator cannot show: random numbers, memory, Wi-Fi,
TLS, the Memory Stick, and how a download survives interruptions. This page has the numbers and
the decisions they settle. Each number comes from a probe EBOOT in `tests/` that can be run again
(see [Testing](testing.md#hardware-tier)); the design itself is described in
[Architecture](architecture.md).

All of it comes from one console. Other models and access points will differ, so read the numbers
as orders of magnitude.

## Native launcher verification

On the PSP-1000 with ARK-5 and 6.61 the tester reported SE 5, HEN 3, Inferno 4 and
POPS 1. The USB report confirmed exports `FF` on `ms0:` and POPS API `0x144`.
The standalone [Launch Lab](launch-lab.md) started all three homebrew disc
formats. The PS1 homebrew ran from the XMB and Launch Lab. The integrated Skiff
Launcher Test opened the ISO from offline details, the CSO from the Triangle
menu, ZSO from details and PS1 through POPS. A repeated ZSO run produced a
matching launch line and fresh 262,144-byte readback. The tester confirmed
List persistence and return to the XMB. [Integrated measurements](home.md#launcher-measurements-24-december-2026)
include a 133 ms frame and the 360 byte increase in fixed app and queue sizes.
Launch latency, ARK-4 and PSP Go internal storage still need separate verification.

The [View timing comparison](home.md#view-timing-test) reproduced a 133 ms
frame during a synchronous settings write. All six changes stalled the UI.
Moving the writes to the existing browsing thread reduced the longest frame
from 166.837 to 16.759 ms. All six writes completed and all 732 measured
frames stayed below 33 ms in the fixed run. Both probes reported 333 MHz
at exit. The earlier launcher log lacked input details, so the exact cause
of that single spike remains uncertain.

On 27 December 2026 the first [Field Test](field-test.md) removed the
deliberately missing entry and retained four installations. The logs show the
offline Recovery request, caller shutdown and a second startup. The tester
confirmed they selected Recovery on the first run. On the repeat run the
tester saw the XMB titles and Spanish damage warning. Field Invalid
(ROM 990001) returned error 223 with no cancellation or launch. The tester
reported missing rows of pixels in `h` and `ñ` in the warning. Separately, a
host test reproduced an input issue where a second confirm press could
dismiss a new warning before its first draw. The controller now consumes
that input before applying the validation result.

With WLAN off and L held at startup, the tester confirmed that Field Update
offered **Why unavailable?** and explained the firmware requirement in English.
This checks the UI with both launch capabilities disabled for one session.
The console still ran ARK-5, so detection on unsupported firmware remains
untested on hardware.

The first View 222 probe recorded 222/111 MHz at entry and 333 MHz at exit.
It reported six successful background saves and no slow frames in 732
samples. The clock check failed, so this is not a 222 MHz measurement.
That version only lowered the clock if it was already high at entry and
only attempted restoration if it had lowered the clock itself. The revised
probe measured 222/111 MHz after two seconds of warmup. Trial one started
at 222 MHz and trials two through six started at 333 MHz. It restored the
original clock. The six successful writes took 118–128 ms on the caller.
All 732 measured frames were below 33 ms with a maximum of 16.718 ms.
Both runs used mixed clocks. The cause of the clock change is unconfirmed.

A third run used a six-second warmup. The diagnostic found 333/166 MHz
after warmup, requested 222/111 MHz once and verified both clocks after
every measured frame. All 732 samples matched and all six settings writes
succeeded. The [222 MHz results](home.md#view-timing-test) include the
separate setup gap and memory samples. The clock request is specific to
the probe.

The same run captured the Spanish warning after the timing trials. At 0.60
scale the last row of both stems of `ñ` was faint or missing on the integer
baseline. At a half-pixel offset both stems reached the last row and the
tilde was distinct. The sample did not reproduce a full gap through `h`.
The tester still saw gaps in both letters in the actual dialog with
the half-pixel adjustment. We reverted that adjustment. The standalone
chart cannot establish that the text renders correctly on first use.

In the Spanish Field Invalid warning, the first presentation differed from
the ordinary redraw at 513 RGB pixels, all around the two occurrences of
`h` and the single `ñ`. The ordinary redraw and the redraw after CPU
writeback and graphics cache flush matched exactly. The tester confirmed
both letters were clear in the final rendering. This localizes the failure
to the first draw. It does not isolate a particular cache operation.

The revised build writes newly decoded font pixels through an uncached
PSP address. It leaves the original draw on screen for hardware verification.
The two diagnostic redraws exist only in Field Test. The PPSSPP gallery
reported 1,935,672 bytes of heap with the revised texture, down from
2,033,976 bytes at the same 10,000-game selection. All 28 gallery frames
matched. The 96 KiB difference is a steady-state emulator measurement.

On 28 December 2026 the PSP-1000 displayed both letters clearly on the first
draw. All three 480 × 24 RGBA crops matched byte for byte, including the
first draw against the previous build’s clear final redraw. The tester
confirmed the result on the display. Validation still rejected ROM 990001
with error 223. The offline sample used 2,056 KiB of heap, down 96 KiB
from 2,152 KiB. Free system memory stayed at 732 KiB. The log recorded
one 33 ms startup frame and a 100 ms interval during the diagnostic
capture, which also took 100 ms in the prior build. This short run did
not measure sustained browsing performance with the revised texture.

The tester paired Field Test with the temporary HTTPS RomM on the LAN,
reached Home and saw covers load when opening game details. The staged
installation starts without cached images. Recently installed reads the
disk cache. The tester also saw a cover load in the PSP system browser
without opening details. A later offline restart displayed cached covers.

While connected, the tester cancelled **Actualizar** on Field Update and
selected **Jugar**. The previously installed ISO passed the 262,144-byte
homebrew check and returned to XMB. Launch latency was not recorded.
This confirms that cancelling the update left a playable local copy.
After reopening online, the tester completed the update. **Jugar** remained
available and **Actualizar** changed to **Reemplazar**. The tester cancelled
the replacement. Field Download (CSO), Field Missing (ZSO) and Field POPS
(PS1) all showed **Jugar** after download. The tester launched the CSO from expanded
Favourites, the ZSO through the Field Tests collection and PS1 from
Recently installed. All three returned to XMB.

On 28 December 2026 USB readback confirmed seven installation records and
four completed jobs with one attempt each and no errors. The updated ISO
(1,841,152 bytes), CSO (630,710), ZSO (863,160) and PBP (1,150,998) matched
their homebrew originals. The synthetic save was unchanged. All four launch
requests had TLS and the worker running before shutdown. Fresh ISO, CSO
and ZSO reports each confirmed 262,144 bytes read back. The ISO report
corresponds to the earlier 1,843,200-byte copy launched before updating.
The PS1 result is the tester's observation of the moving bar.

In the next session the tester started the 32 MiB synthetic payload and
queued a CSO replacement. Cancelling the launch prompt left the transfer
running. **Pausar descargas y jugar** then launched the updated ISO, which
passed its homebrew check. On reopening Skiff online, the tester saw the
payload resume partway through and both jobs finish. USB readback showed
both jobs complete, with two attempts for the payload and one for the CSO.
The payload matched the seed size and CRC, and the CSO matched the lab
image. The queue also retained a cancelled ISO replacement with zero
attempts. The installed ISO still matched the updated lab image.

During **Skiff Convert Slow**, Play on Field Update displayed the wait
message. The worker polled again after 30 seconds and installed a 9,007-byte
CSO. Its decompressed 65,536 bytes matched the seed ISO's SHA-1. Three
seconds after installation the log recorded another Field Update handoff.
The fresh ISO report confirmed a 262,144-byte read and the tester returned
to XMB. Neither synthetic transfer fixture was launched.

On **Skiff Save Disc**, the tester saw **Sincronizada** on the first sync
and **Ya sincronizada** after quitting, reopening online and syncing again.
The 512 KiB DATA.BIN in the temporary server's SKIF00002 archive matched
the staged private save by SHA-256. This checks upload and persistence.
The first restore after moving the private save to a verified Mac backup
failed with 309. The 528,658-byte archive also held a 4,096-byte macOS
AppleDouble file. On PSP the first stage check and recovery both found
the folder, then sceIoGetstat returned 0x80010002 for `._DATA.BIN`
before the check reached `DATA.BIN`. The live folder remained absent.
PPSSPP 2.0 restored the same archive with both files byte-identical to
the backup.

A separate PSP filename test wrote 4,096 bytes to `._DATA.BIN`. Both
the PSP directory listing and USB readback showed `._DA`. Reopening
the requested name failed immediately. A rename to `._MOVE.BIN` produced
`._MO`, while `._longname.bin` and `.hidden` survived intact. PPSSPP
preserved all names. Restore now checks for paired AppleDouble metadata
before creating a file, keeping it in the archive checksum.

The same PSP then restored the original archive in 1,894 ms after a
1,271 ms download. USB readback found only DATA.BIN, identical to the
524,288-byte Mac backup. The work directory was empty. A second sync
reported unchanged despite the distinct local and server hashes.

The tester noticed that choosing **Sincronizar partida** briefly returned
to ordinary details during negotiation. The updated Field Test displays
**Comprobando partidas...** immediately. The tester confirmed the transition
on the PSP with the already-synced save. Host tests separately cover a
delayed choice, input arriving with its response and an automatic upload.

During a replacement of the 32 MiB payload, sleep interrupted the first
attempt after 7,327,365 bytes. Skiff detected storage after nine polls and
rejoined Wi-Fi automatically. The server delivered a full 33,554,432-byte
HTTP 200 response on retry. USB readback confirmed the final CRC. The first
build did not record the requested offset, so it cannot distinguish a lost
checkpoint from a server declining a range. The earlier pause-and-launch
case received HTTP 206 with 5,222,779 bytes remaining.

After closing and reopening the partial file at periodic checkpoints, the
repeat sleep test resumed on attempt two. The partial file held 7,343,749
bytes. Skiff requested the last verified offset of 4,198,021, rewriting
3 MiB beyond the checkpoint. Both the PSP and RomM recorded HTTP 206
and 29,356,411 response bytes. The queue reported completion and USB
readback verified the 33,554,432-byte payload against its seed CRC.
This confirms resume on this run. The first restart's cause remains open.

In a separate WLAN switch test Skiff received 12,455,557 bytes before
the connection dropped. It waited for Wi-Fi and rejoined automatically.
The saved offset, partial file length and next request all matched that
byte count. Both logs showed HTTP 206 with 21,098,875 bytes remaining.
The replacement finished on attempt two with no rollback. USB readback
confirmed the full 32 MiB payload matched the seed CRC.

With the paired Field Test and WLAN disabled, the tester confirmed that
Installed opened with cached covers and Field Download (CSO) passed its
homebrew check. With WLAN enabled, Square during startup opened Installed
offline and a second Square reconnected to the temporary RomM server.
USB readback confirmed a fresh 262,144-byte CSO check with TLS and the
download worker both off at handoff.

Field Recovery validated online with TLS and the worker active. After
the simulated pre-ARK failure the browsing thread stopped and Skiff
restarted with all nine records intact. Field Update then validated
with the recovery flag set and TLS and the worker active again. A fresh
ISO report confirmed the 262,144-byte read. This covers the simulated
failure path. A real firmware call returning an error remains untested.

With WLAN enabled and the temporary HTTPS proxy stopped, the tester
confirmed that Square on the connection error opened Installed offline
with cached covers. Restarting the same proxy restored the HTTPS heartbeat
without resetting the test server or pairing. The tester pressed Square
from the offline library and returned to Home in the same session without
entering another code.

The tester then enabled **Iniciar sin conexión**, quit with HOME and opened
Field Test with WLAN still enabled. Installed appeared without connecting.
**Field Retro → Instalación** showed the NES location. Navigation still
worked after sleeping and waking on the list. The tester disabled the
setting again before exiting. The temporary server and its volumes were
removed after the session.

The first four online launch sessions sampled up to 3,279 KiB heap and as little as
68 KiB free system memory. The slow-frame log recorded 50 library and
two details frames at 33 ms each. All entries of 50 ms or more occurred
during connection or pairing, with a maximum of 467 ms on Connecting.
These are interactive sessions with different workloads from the offline
benchmark.

The tester reported a single footer flash on opening details. The loading
view initially laid out secondary actions from the left margin, then moved
them to insert the primary action. Details now reserve fixed positions.
Host tests delay the response and press Confirm as Play or Download arrives.
The gallery compares the pixels of the remaining controls in both languages.
On 28 December 2026 the tester repeatedly opened Field Update and Field
Download in the online PSP system browser on the PSP-1000. **Descargas**
and **Atrás** stayed in place as **Jugar** and **Opciones** appeared.
The tester saw no flash.

The existing 222 MHz browsing reference remains 7 of 1,218 frames over 33 ms,
none over 50 ms, about 2,409 KiB peak heap and 700 KiB free system memory.
The launcher branch's **PPSSPPHeadless 2.0** cold synthetic run measured
2,259 KiB peak heap across the browsing phases and 3,208 KiB in the download
phase. The retry phase reached 3,213 KiB. No cold browsing frame exceeded
33 ms in the emulator. These workloads and clocks differ from the hardware
reference. Remeasure on the console before drawing performance conclusions.

### Combined branch on the PSP-1000

On 28 December 2026 the tester ran Field Test from `d21d1ad` on ARK-5 and
6.61. The temporary server added 120 synthetic PSP entries with 80 covers
in Field Endurance. RomM sent a CSO, a PS1 PBP and a zipped NES fixture.
All three queue entries finished. USB readback matched the two homebrew
files and the 32,768-byte extracted cartridge byte for byte. This run
tested installation only. The PS1 fixture was a single-disc PBP.

The log contained 84,951 sampled frames across the session, including idle
time and two sleeps. At the last artwork report the seven slots had handled
96 loads, 50 disk hits and 89 evictions. Sampled heap peaked at 2,256 KiB
and ended at 2,190 KiB. Free system memory ended at 68 KiB with a 48 KiB
largest block. One 50 ms library frame occurred outside the wake windows.
The two wake windows included 266 and 254 ms frames.

After the first sleep, two groups of three Wi-Fi joins failed with
`sceNetApctlConnect` returning `0x80410106`. Skiff displayed error 110
twice. A later attempt connected. After the second sleep two attempts
failed before recovery within the retry limit. The log does not establish
why those joins failed. Artwork continued loading after recovery.

The offline release check used the packaged executable in a separate
app folder. Only the XMB title and background differed from the package.
Skiff opened a v0.7.0-style installation record and launched the homebrew
ISO. The disc showed the OK marker after reading its test pattern. It
could not save its optional report because the Launch Lab report directory
had already been removed.

On 29 December 2026 the tester used the same offline release build to
launch a two-disc PS1 game on the PSP-1000 with ARK-5 and firmware 6.61.
rom-converto v0.28.0 converted a local M3U playlist and two CHDs into a
single EBOOT. USB readback matched the original conversion. Skiff launched
the game through POPS, the HOME menu listed both discs under **Cambiar el
Disco**, and quitting returned to the XMB.

On 31 December 2026 the tester paired Skiff Alpha Test with a disposable
RomM 5.6.0-alpha.1 server over HTTPS and downloaded a two-disc homebrew
playlist from game details. The server used its bundled rom-converto 0.29.0
with the multi-disc table configured. Skiff installed one EBOOT and launched
it through POPS on the PSP-1000. The sailboat animated and the HOME menu
listed both discs. The demo never requests a disc change, so this run could
not verify continued play after switching discs.

On 1 January 2027 the tester ran Field Test from `a95a1a5` (`main` with the
whole 0.8.0 feature set) on the PSP-1000 with firmware 6.61 and ARK-5, over a
phone hotspot the Mac reported as WPA2, with the WPA2 mod turned on. Connecting
took three tries (error 103 twice and one refused join), then held:

- **Sleep during a 64 MiB download:** the connection was lost after 13,782,661
  bytes. After waking, the Memory Stick was ready after 10 polls, the Wi-Fi
  joined again and the download resumed from that byte with HTTP 206.
- **Play during the same download:** the download paused at 22,191,330 bytes,
  the homebrew ISO launched, and reopening Skiff resumed from there. The
  finished file matched RomM's size and CRC-32.
- **RomM out of reach for 65 s with Downloads open:** claims failed with 102
  and 103, then a game sent after the server came back was claimed within
  15 s and downloaded without restarting Skiff. It matched its original.

Play was refused once with "Wait for the current operation to finish". The
claim Skiff makes every 10 s took 3,063 ms beside the download, and Play was
pressed during it. Play now drops such a claim instead.

The fix (`fd4209e`) ran on the same PSP that day, with the test server holding
every claim for 25 s. Play was pressed 8 s into a claim, beside the download: no
notice appeared, Skiff dropped the claim and launched the homebrew ISO 0.7 s
later. Earlier runs of the fix resumed the download from the byte where Play had
paused it. Joining the hotspot failed nine times in a row before one of those
runs.

## Test setup

| | |
|---|---|
| Console | PSP-1000 (32 MB RAM), firmware 6.61 with ARK-5, on AC power |
| Memory Stick | 64 GB, 84% full during the resume and speed runs |
| Wi-Fi | open access point on channel 6, signal 95–100%, WLAN Power Save off unless stated (the W7 resume runs did not record it) |
| Server | the [test RomM](testing.md#integration-server) (RomM 5.3.1 behind Caddy, 5.4.0 for save sync and sends) on a Mac on the same LAN; TCP connect ≈10 ms |
| Dates | 2026-10-04 to 2026-10-12 |

## Decisions at a glance

| Question | Finding | Decision |
|---|---|---|
| Where TLS gets its randomness | KIRK's output differed on 9 launches, power cycles included; 5 ms per request | KIRK through ARK alone, nothing mixed in ([entropy](#entropy)) |
| CPU clock while online | HTTPS 349 → 462 KB/s at 333 MHz; the clock only changes before the network modules load | 333 MHz while the network is up, 222 MHz after ([throughput](#throughput)) |
| Cipher | ChaCha20 about 340 KB/s, AES-128-GCM 172–183 KB/s | ChaCha20 first, AES-GCM as fallback (Mbed TLS's default order) |
| Client certificate type | handshake 0.69 s with ECDSA P-256, 2.07 s with RSA-2048 | the guide recommends ECDSA P-256 ([TLS](#tls)) |
| curl buffer, socket receive buffer | no effect beyond noise; a 128 KB receive buffer broke the network stack | defaults; never raise `SO_RCVBUF` to 128 KB |
| How downloads write | while the Memory Stick writes, Wi-Fi data stops arriving; 64 MiB took 221 s with 128 KB writes, 160 s with 1 MiB writes, 211 s with a writer thread | 1 MiB writes on the download's thread, no writer thread ([download speed](#download-speed)) |
| How save uploads read | S1.6: 8 MB in 68 s (123 KB/s) read 16 KB at a time, against 290 KB/s for a save download in the same session; the 0.1 s pick-up after each Memory Stick pause, 512 times, is about the 50 s lost | 1 MiB reads (`SKIFF_ROMM_UPLOAD_BUFFER_BYTES`); no gain shown on hardware yet ([save sync](#save-sync-s1)) |
| Sleep during save sync | after waking, requests went out before the Wi-Fi was joined again (102), and the Memory Stick and files opened before failed (302, 402) | join again before the next request, take a call cut by a sleep as a lost connection and run it once more, settle a cut restore up to 3 times ([save sync](#save-sync-s1)) |
| Integrity check | zlib CRC-32 33 MB/s, MD5 11 MB/s, SHA-1 8.2 MB/s | CRC-32 computed inline, against RomM's |
| Warm-up after joining, WLAN Power Save | Power Save adds 100–200 ms jitter to some requests, no throughput loss | no warm-up; both settings supported |
| Network picker | a saved profile joins without it in 7.3 s | join the profile; the picker is the fallback ([Wi-Fi](#wi-fi-and-memory)) |
| Font | Latin font 208 KB of heap; with Japanese 2067 KB | Latin only for now ([UI](#ui)) |
| Recovery after a suspend | rejoining the profile was enough (8 s); the CPU stayed at 333 MHz; open files stopped working | rejoin, reload the modules only if that fails; open files per attempt ([resume](#resume-and-power)) |
| Checkpoint interval | syncs cost 0.24 s per 64 MiB | every 4 MiB |
| Auto Sleep during a download | no suspend in 270 s with `scePowerTick()` every 5 s | keep-awake on during jobs |
| Date for certificate checks | the C library's `time()` has no date on a PSP | Mbed TLS reads the real-time clock (`sceRtc`) |
| Worker thread stack | 11,952 of 65,536 bytes used in every run, a module reload included, in the jobs probe and in the app; it leaves 84 KB of system memory once joined | 32 KB ([worker thread](#worker-thread), [the app](#the-app)) |
| Trusted CAs | the full Mozilla bundle costs about 200 ms and 280 KB of heap per new connection | ship it whole ([the app](#the-app)) |
| Queue and the UI | the UI waited 113 ms on the queue's lock while the worker saved the queue file | two locks: the UI's reads never wait for a save |
| Screen during downloads | user mode can set the firmware's backlight-off time (30–120 s took); the screen went dark on battery and AC; the press that lights it reaches the program; a power cycle brings the player's time back | 60 s while downloading, the player's time after and at quit, the waking press held back ([backlight](#backlight)); the app does so (B5) |
| How often to claim games sent from RomM | I1: an empty claim took a median 168 ms while idle (5% took 0.8–1.6 s, two about 7 s); with claims every 20 s a send was too slow to wait for | every 10 s (#108); 5 s would double the claims for 2.5 s less wait on average ([sends](#games-sent-from-romm-i1)) |

## Entropy

[KIRK probe](testing.md#kirk-probe), 2026-10-04 and 2026-10-05. Design:
[Randomness for TLS](architecture.md#randomness-for-tls).

| Item | Value |
|---|---|
| 128-byte request (what Mbed TLS asks for), mean / max | 4.94 / 5.11 ms (≈154 µs per `sctrlKernelRand()` call) |
| `psa_crypto_init()` (seeds Mbed TLS once per session) | 10.7–11.0 ms |
| First values across 9 launches, power cycles included | all different |
| 1024 values in one run | no repeats; bit and byte counts inside 5σ (χ² 257.4) |
| Uptime when the probe started, every launch | 5.92–5.95 s |

The system timer restarts at every launch, so a seed taken from it would repeat; KIRK's sequence
does not, so nothing is mixed into it.

## Wi-Fi and memory

[Network probe](testing.md#network-probe) and [UI prototype](testing.md#ui-prototype),
2026-10-05.

| Item | Value |
|---|---|
| System memory free before the network modules (largest block) | 764 KB (512 KB) |
| After loading them (common + inet, apctl) | 164 KB (84 KB): they take 600 KB |
| Once joined | 148 KB (80 KB) |
| After unloading | 764 KB again |
| Heap used by TLS at its peak | 72 KB (TLS uses the heap, not system memory) |
| Joining a saved profile (`sceNetApctlConnect`), no picker | 7.3–7.4 s, once 11.1 s |
| Network picker (`sceUtilityNetconf`) from the GU loop | works; disconnecting takes 1050 ms |

Skiff's heap takes all but 1 MB of user memory, so the network modules leave about 150 KB of
system memory, in blocks of at most 80 KB. Thread stacks come from there: the worker thread must
fit, or the heap must shrink (see [open questions](#open-questions)).

## TLS

Network probe and [benchmark](testing.md#benchmark), 2026-10-05; TLS 1.3 with
ChaCha20-Poly1305, negotiated with Caddy.

| Item | Value |
|---|---|
| Handshake, median of 5, 222 MHz: no client certificate / ECDSA P-256 / RSA-2048 | 590 / 692 / 2071 ms |
| Handshake at 222 / 333 MHz | 595 / 400 ms |
| TLS 1.2 against 1.3, same cipher | same handshake time |
| A second request on a kept connection | 48 ms, no new handshake |
| The C library's `time()` | time of day only (36834 s at 09:13 UTC): every certificate looked "from the future" |
| PSP clock set to 2000 | reported as a wrong date (`SKIFF_ERR_NET_TLS_CLOCK`, 108) |

`time()` is why Mbed TLS reads the date from the real-time clock instead
([The PSP's clock](architecture.md#the-psps-clock)).

## Throughput

[Benchmark](testing.md#benchmark), 2026-10-05: a 4 MiB file, 3 runs each, median, no Memory Stick
writes unless stated.

| Download | 222 MHz | 333 MHz |
|---|---|---|
| HTTPS, ChaCha20 (CPU busy) | 339–376 KB/s (80–85%) | 469–487 KB/s (≈72%) |
| Plain HTTP | 438–472 KB/s | 420–492 KB/s |
| Skiff's transport (curl defaults) | 349 KB/s | 462–467 KB/s |
| HTTPS, AES-128-GCM, TLS 1.3 / 1.2 | 172 / 183 KB/s | — |
| HTTPS with synchronous 128 KB Memory Stick writes | 340 KB/s (−3%) | see [Download speed](#download-speed) |

At 222 MHz the CPU is the limit; at 333 MHz HTTPS and plain HTTP are equal, so the limit is the
802.11b radio, at about 500 KB/s (4 Mbit/s). At 460 KB/s a 700 MB game takes about 26 minutes.

| Decryption on the CPU, 222 MHz | Speed |
|---|---|
| ChaCha20-Poly1305 | 3014 KB/s (72 cycles per byte) |
| AES-128-GCM | 368 KB/s (588 cycles per byte) |

Also measured, without effect beyond noise: curl's receive buffer from 16 to 512 KB, and a socket
receive buffer of 32 or 64 KB. A 128 KB receive buffer broke the network stack for the rest of the
run (156 KB of system memory left). WLAN Power Save: with it off, connects took 7–17 ms; with it
on, most took under 10 ms but some 178–208 ms, and a request after 15 s idle took 162 ms instead of
53 ms. Throughput was the same either way.

The first request after joining took 3.3 s once (later ones about 0.7 s); the benchmark did not
see it again in 4 runs.

## Memory Stick and hashing

Benchmark, 2026-10-05, 222 MHz.

| Item | Value |
|---|---|
| Writes in 16–512 KB blocks (16 MiB) | 9–13 MB/s |
| Reads | 9–11 MB/s |
| zlib CRC-32 / table CRC-32 / bitwise CRC-32 | 33 MB/s / 4.8 MB/s / 733 KB/s |
| MD5 / SHA-1 | 11 / 8.2 MB/s |

These are the Memory Stick on its own. During a download it is much slower, and it holds up the
network: see [Download speed](#download-speed). At 470 KB/s the CRC-32 costs about 1% of the CPU. The network probe's first download (193 KB/s)
was held back by the probe's own checksum (598 KB/s), not by the network.

## UI

UI prototype, 2026-10-05. Design: [UI: GU + intraFont](architecture.md#ui-gu--intrafont).

| Item | Value |
|---|---|
| Latin firmware font (`ltn0.pgf`, medium cache) | 208 KB of heap, loaded in 49 ms |
| Latin and Japanese (`jpn0.pgf`) | 2067 KB of heap; the Japanese font loads in 967 ms |
| A 20-item list, drawn and rendered | mean 4.8 ms, longest 27.8 ms; 1 of 1743 frames over 16.7 ms |
| On-screen keyboard, network picker | both open and close from the GU loop |

## Where PPSSPP differs

The emulator tier runs every probe in CI, but these differences only showed on hardware:

- PPSSPP has no ARK, so KIRK, TLS and everything past `curl_global_init()` can only be checked
  there for the refusal path.
- The network modules take 169 KB of system memory in PPSSPP and 600 KB on the PSP.
- PPSSPP's replacement fonts used 4.9 MB of heap with Japanese; the firmware's fonts use 2067 KB,
  and the Latin font alone 208 KB.
- intraFont turns depth testing back on after printing. Without a depth buffer the PSP then
  discards rectangles drawn afterwards; PPSSPP draws them.
- A suspend cannot be tested in PPSSPP; on the PSP it invalidates open files.
- The worker thread used 4 KB of stack in PPSSPP, where TLS cannot start, and 12 KB on the PSP.

## Resume and power

[Resume probe](testing.md#resume-probe), 2026-10-06: a 64 MiB file over TLS 1.3 with ChaCha20 at
333 MHz, two runs, written in 128 KB blocks (the speeds below are why that changed: see
[Download speed](#download-speed)). Design: [Threads, power and suspend](architecture.md#threads-power-and-suspend)
and [Downloads and storage](architecture.md#downloads-and-storage).

| Scenario | What happened | Speed |
|---|---|---|
| Restart (new connection at 40%) | resumed with 206 from the saved offset; CRC-32 matches | 210 / 275 KB/s |
| Wi-Fi switch off at 20%, on again | noticed 1.7 s after the last byte; profile rejoined in 13.1 s; 206; CRC-32 matches | 231 KB/s |
| Suspend at 20%, wake after 5 s | the stop hook fired on its first poll after waking; rejoining was enough (8.1 s, no module reload); CPU still at 333 MHz; 206; CRC-32 matches | 235 KB/s |
| HOME menu for 10 s | the download kept going | 246 KB/s |
| Auto Sleep at its shortest, no input | 0 suspends in 270 s | 243 KB/s |
| Clock after unloading the network | back to 222/111 MHz | — |

A suspend also invalidates files left open on the Memory Stick: the probe's `result.txt` stopped
receiving lines after waking. Every download attempt therefore opens and closes its own files.

Storage time in the second run (238 s in total):

| Operation | Calls | Total | Longest |
|---|---|---|---|
| Write (128 KB) | 532 | 26.3 s | 225 ms |
| Sync | 35 | 0.24 s | 20 ms |
| Open, close, rename, remove | 50 | 0.34 s | 22 ms |

### Backlight

[Backlight probe](testing.md#backlight-probe), 2026-10-11 (row B4), the same PSP-1000 started on
battery (100%), its Backlight Auto-Off at 5 min. The keep-awake tick stops only the auto-sleep, so
the firmware turns the screen off during downloads at the player's own setting; the question was
what a user-mode program can change about that.

| Question | Answer |
|---|---|
| Off times down to 30 s, below the XMB's shortest (2 min) (`sceImposeSetBacklightOffTime()`) | 30, 60 and 120 s all accepted and read back |
| 60 s and no input, on battery | the screen went dark after about a minute (X pressed at 66 s), with no dimmed step first |
| The same on AC power | dark too (X at 64 s): the charger does not keep the backlight on |
| The press that lights the screen again | reaches the program as an ordinary button press |
| After HOME → Quit | the XMB's menu showed the player's 5 min |
| After a power cycle | the player's 300 s: the probe's 60 s did not last |

The app (row B5, 2026-10-12, the player's Backlight Auto-Off at 2 min), from its `backlight:`
lines: 60 s while a download ran, the player's 120 s again once the queue emptied and at quit, and
with Off a download never darkened the screen. The press that lit the screen again did nothing
else; the one logged came at the player's 120 s after the download, not during it, through the
same filter.

## Download speed

The resume runs downloaded at 210–275 KB/s, against 462 KB/s for the benchmark's transport, which
writes nothing. The resume probe's `speed` scenario (`scenarios=speed`) measured each part alone,
in one session, over four runs on 2026-10-06: 64 MiB at 333 MHz.

| Measurement | Result |
|---|---|
| Memory Stick alone, 128 KB writes from a 64-byte-aligned buffer / one 8 bytes off | 12.4–13.2 / 10.3–11.5 MB/s (9–12 ms per write); no slower as the file grows |
| Memory Stick alone, one 128 KB write every 300 ms (a download's pace), Wi-Fi idle | 13–14 ms per write |
| Network alone (CRC-32, nothing written), WLAN Power Save on / off | 398–448 / 457–489 KB/s |
| Whole download, 128 KB writes, WLAN Power Save on / off | 282 / 296–307 KB/s; **49 ms per write** |
| Whole download, 1 MiB writes | 386 KB/s, then **410 KB/s** (160 s) once the engine wrote 1 MiB itself |
| Whole download, 128 KB writes handed to a writer thread | 310 KB/s; the download's thread waited 0.8 s in total, the writer 25.4 s |

Buffer alignment, WLAN Power Save and an idle Memory Stick waking up are not the cause: a write
takes 10–14 ms in all those cases, and 49 ms only while Wi-Fi data is arriving. The writer thread
shows the cost is not the download's thread being blocked: while the Memory Stick writes, Wi-Fi
data stops arriving whichever thread writes, so the two compete for the hardware (presumably a
shared bus or driver; not verified). Every write is therefore also a pause in the transfer, which
takes about 0.1 s to pick up again (512 such pauses cost about 50 s per 64 MiB). Fewer, larger
writes keep the pauses down: with 1 MiB writes a download takes 160 s, about the network alone
(136 s) plus the Memory Stick's writing time (23 s).

The benchmark's 3% cost of writing (above) was measured at 222 MHz, where the CPU, not the radio,
was the limit, so the radio was often idle while the Memory Stick wrote.

Decision: downloads write 1 MiB at a time, on their own thread
(`SKIFF_DOWNLOAD_WRITE_BUFFER_BYTES`). A writer thread is not worth its complexity. At 410 KB/s a
1 GB game takes about 43 minutes.

## Worker thread

[Jobs probe](testing.md#jobs-probe), 2026-10-07 and 2026-10-08: the download queue on its worker
thread (priority 0x30, the UI 0x20, stack 64 KB) fetching a 64 MiB file over TLS 1.3 at 333 MHz,
while the main thread draws a frame every vertical blank. Six runs turned the Wi-Fi switch off and
on, five of them also suspended the PSP, and one was quit with HOME and relaunched. Design:
[Threads, power and suspend](architecture.md#threads-power-and-suspend).

| Item | Value |
|---|---|
| Worker stack used | 11,952 of 65,536 bytes, the same in every run, including one that reloaded the network modules (PPSSPP, without TLS: 4,076) |
| System memory once joined / with the worker started | 148 KB (largest block 80 KB) / 84 KB (80 KB), unchanged while downloading |
| Heap in use once the worker started | 405 KB with the UI (its font included), 248 KB without |
| Drawing a frame (text, progress bar) | mean 1.4–1.5 ms, longest 26 ms |
| Download speed, per attempt | 345–445 KB/s while drawing (once 218 KB/s after a suspend, not seen again), 431–489 KB/s without; on 2026-10-08 a download without drawing ran at 359 KB/s, and two hours later at 480 KB/s |
| Longest wait for the queue's lock | 113 ms at the end of a job (the save) with one lock; 0 ms with two |
| Stopping the worker | 210–247 ms |
| Wi-Fi switch off: noticed / bytes again after switching on | 150–684 ms / 6.4–12.8 s |
| Suspend: bytes again after waking | 11.7–16.8 s |
| HOME → Quit at 65%, then relaunch | the job resumed from its `.part` file and finished; CRC-32 matches |

Drawing costs about 1.4 ms of each 16.7 ms frame. Speed between runs varied more than that (the
signal moved between 75% and 100% within single runs), so a comparison of two runs cannot show
it, and the download stays limited by the radio, not the CPU.

Rejoining the access point failed in about a third of recoveries, after either interruption: 2 of
5 suspends and 2 of 6 Wi-Fi switch tests, with `sceNetApctlConnect` returning 0x80410106 or
0x80410D16; once a module reload failed too. The queue's recovery (rejoin, then reload, then retry
after a pause) brought every download back.

Before `skiff.log` kept refused lines, the line written just after waking was lost in all three
runs that suspended; it is kept now.

The power callback reaches the program about 2.2 s after the frame that spans a sleep, so a
check that something "happened during a suspend" has to wait that long for it.

## The app

[The app on a PSP](testing.md#the-app-on-a-psp), 2026-10-09 (row A1): the app against the test
RomM with a 67-ROM library, `ca_file` set to the Mozilla bundle plus the test CA, `[log] level =
debug`. It paired, browsed all three pages, downloaded four games (64 MiB, 1 MiB, 256 KiB, 2 KiB)
through a Wi-Fi switch test, a suspend, the HOME menu, HOME → Quit and a relaunch, and replaced an
installed copy. The launch check it downloaded, a home-made disc image as `.iso` and `.cso`, booted
from the XMB through ARK's ISO loader and read its whole pattern file back.

| Item | Value |
|---|---|
| First request on a new connection (handshake, CA bundle parsed) | 805 and 761 ms; 590 ms without the bundle ([TLS](#tls)) |
| Heap before / after the first connection | 752 / 1105 KB; 2.4–2.5 MB while the worker downloads |
| System memory with the worker started | 84 KB free (largest block 80 KB), 148 KB before |
| Worker stack used | 11,952 of 65,536 bytes, as in the jobs probe |
| Library page request (25 ROMs, 40–61 KB of JSON) | 125–438 ms |
| Time between frames | mean 16 ms; at most 266 ms while downloading; 1.0 and 2.6 s once each while library pages arrived; 1.75 s on one slow pairing check |
| Wi-Fi switch off and on / suspend | bytes again after about 23 s (a rejoin failed, the reload worked) / 16 s |
| HOME → Quit, relaunch | joined the saved connection without the picker in 7.5 s; the download resumed |

RomM 5.3.1's pairing page reads the code only from its address (`/pair/device?user_code=`): it
has no field to type the code into, so Skiff shows the address with the code in it.

### A real RomM, with the browsing thread

2026-10-10, the same PSP-1000: `main` after #65–#67, unzipped over 0.2.0 as a player updates,
against the maintainer's own RomM 5.3.1 over public HTTPS with the bundled `cacert.pem` (no
`ca_file`), `[log] level = debug`. Browsing, scrolling past loaded rows, Back from a game still
loading, a download, all as expected.

| Item | Value |
|---|---|
| Time between frames while browsing | mean 16 ms, longest 16 ms, in every 10 s window with requests |
| Library page request (25 ROMs, 150–171 KB of JSON) | 395–691 ms; the first request on a new connection 2.3 s |
| Name lookup (`skiff_psp_net_resolve()`) | 4–11 ms |
| System memory with the worker and the browsing thread | 84 KB free (largest block 80 KB) |
| Browsing thread stack used | 9,328 of 32,768 bytes |
| Worker stack used | 12,424 of 32,768 bytes |
| Frames still over 100 ms | 3.2 s at launch (the first free-space query); 467 ms while TLS starts; 116–233 ms around queueing a download |

### Covers

2026-10-10 (row A2), the same PSP-1000: #74 against the test RomM with a 60-ROM library, 20 of
them with a synthetic 600×800 PNG cover (RomM's small cover: 240×320, about 108 KB) and one with a
JPEG cover, `[log] level = debug`. Opened covered games twice, pressed Back while covers loaded,
opened the JPEG and coverless games, opened covers during a 64 MiB download, quit and relaunched.
The maintainer saw the covers beside the details with the text unmoved and no visible banding in
the 16-bit colour.

| Item | Value |
|---|---|
| Cover from RomM | fetch 211–431 ms (the request alone 199–370 ms), **decode 319–325 ms** at 333 MHz |
| Cover from the Memory Stick cache | 29–44 ms, no decode, also after quitting and relaunching |
| Time between frames while covers load | no frame over 16 ms from fetching, decoding or caching a cover, with or without a download; the only longer frames in those windows were the details' free-space query (200 ms while a download wrote) and queueing a download (183 ms), both from before covers |
| Browsing thread stack used | 9,768 of 32,768 bytes (9,328 before covers) |
| System memory with both threads | 84 KB free (largest block 80 KB), unchanged |
| Heap | 1.3 MB browsing, 2.7 MB while downloading |
| Cache | one 68,196-byte file per covered game opened |

Decoding a cover takes about a third of a second, ten times the guess made before measuring, so
it belongs where it is, on the browsing thread: a cover seen for the first time appears 0.5–0.8 s
after the game's details (fetch and decode), one seen before in about 40 ms. The JPEG cover was refused
(210) and left the placeholder; a cover being loaded when the player pressed Back was cancelled
and dropped.

### Favourites

2026-10-11 (row A3), the same PSP-1000: `main` after #77–#83 against the test RomM with a 67-ROM
library, 36 of them favourites in two collections, `[log] level = debug`. Switched to the
favourites and back, scrolled both pages, opened a favourite, started "Download all" and backed out
of its confirmation, queued all of it, pressed START again while it downloaded, quit in the middle
and relaunched.

| Item | Value |
|---|---|
| Favourites page request (25 and 11 ROMs, 62 and 27 KB of JSON) | 396–444 ms and 220–456 ms |
| Checking every favourite (both pages with their files, 76 and 33 KB) | 0.55 s; 1.3 s when the first request took 1.06 s, and while downloading |
| What the check found | 34 to download (67,500,032 bytes), 2 refused (the `.zip` and the name with a control character); the long name downloaded under its shortened name |
| Queueing the 34 games | one save of `queue.json`; no slow frame, longest frame 33 ms (a single game queued alone took 116–233 ms) |
| START again while downloading | 1 installed, 33 already queued, nothing queued twice |
| Quit and relaunch mid-batch | the interrupted download resumed (2 attempts) and the rest followed, in name order |
| Browsing thread stack used | 9,272 of 32,768 bytes |
| System memory with both threads | 84 KB free (largest block 80 KB), unchanged |

The check finished in about half a second on the LAN, so Back during "Checking favourites" was
not caught on hardware (the unit tests cover it); Back at the confirmation queued nothing. The
only frames over 16 ms were one 33 ms frame in each of the two 10 s windows that first showed the
confirmation and the "Added 34 downloads" message. One library page requested seconds after the
64 MiB download started took 5.1 s (the next took 191 ms).

### Save sync (S1)

[The app on a PSP](testing.md#the-app-on-a-psp), 2026-10-12 (row S1), the same PSP-1000: the test
RomM on 5.4.0 with a 60-ROM library, the synthetic save disc (`SKIF00002`), one UMD game of the
maintainer's own as a `.cso` (RomM read its save ID, `folder-prefix`, from the CSO) and PPSSPP
1.20.4 on macOS, `[log] level = debug`. The steps ran on `main` after #95–#98; the sleep step
(S1.7) and the timings ran again on #99 and #100.

| Step | Result |
|---|---|
| S1.1 Pair again | all 7 scopes recorded; the queue and installed games kept |
| S1.2 PSP → RomM | the game, not installed by Skiff, synced once from its details (□ Sync save); after that the check at launch uploaded its changes by itself |
| S1.3 PSP → PPSSPP | the PSP's unit, unzipped into PPSSPP's `PSP/SAVEDATA/`, loads in PPSSPP 1.20.4 |
| S1.4 PPSSPP → PSP | a PPSSPP save uploaded as Argosy does (emulator `ppsspp`, slot `autosave`, a deflated zip with folder entries) was downloaded by the check at launch after a backup, and loads on the PSP (PPSSPP's `EncryptSave` at its default) |
| S1.5 Changed on both | Skiff asks; Use RomM's restores RomM's after a backup; Keep this PSP's uploads with `overwrite`, and RomM keeps the other save in its history |
| S1.6 Wi-Fi switch off during an 8 MB upload | 103 after about 54 s, nothing in RomM; the retry uploaded |
| S1.7 Sleep during a sync | passed on #100, after the four fixes below |
| S1.8 Read back | frames 16 ms (longest 33 ms) while syncing; the browsing thread's lowest free stack 21,960 bytes; 84 KB of system memory free; no token or header value outside `config.ini` |

The first S1.7 runs slept during the download or the extraction, before #99, and each found a way
waking went wrong. No run touched a live save before the restore's journal existed.

| After waking | Seen | Fix (#99) |
|---|---|---|
| Closing RomM's sync session | 402: curl could not read the CA file yet | a call cut by a sleep counts as a lost connection (111), whatever error it saw, and RomM's session is left to expire rather than closed over a dead connection |
| The save download | 302: the `.part` file opened before the sleep could not be written | the same; a transfer the player started runs once more after the join |
| The next request | 102: the access point still reported an address (`GOT_IP`), so the join ended at once | a connection joined before the last sleep is never taken as standing |
| Settling the cut restore | 302 at once, before the Memory Stick answered, which stopped save sync for the session | settled again up to 3 times, 2 s apart, before any other save call |

On #100's release EBOOT (23d13fc), with a 64-file 8 MB save so that step 5 of the restore
(replacing the live folder) lasted long enough to sleep in it, the sleep landed in step 5: the
settle right after waking failed with 302, the next one (16 s later) redid step 5 from the journal
(308), the downloaded unit was removed, the Wi-Fi was joined again (one 0x80410106, then joined in
7 s), the transfer run again found the save in sync, and all 64 files matched RomM's. No 102, 302
or 402 reached the player.

S1 first ran the **debug** EBOOT (`scripts/memstick.sh` installs `build/psp`, built `-O0`).
Since #100, MD5 is unrolled by round and built `-O2` in the debug EBOOTs too, hashing for RomM
skips the CRC-32 a zip needs, the restore checks RomM's hash on its first read of the unit (two
reads, not three), uploads read 1 MiB at a time, and the launch's free-space count runs on the
browsing thread after the starting screen's own reads. An 8 MB save:

| Item | Debug EBOOT, before #100 | Release EBOOT, #100 |
|---|---|---|
| Hashing the save's folders | 7.8–8.3 s | 1.58 s; 2.2–2.4 s as 64 files |
| Download (request) | 29 s | 25–32 s |
| Restore | 39 s: the unit read whole three times, each with CRC-32 and MD5 | 14–18 s: it writes about 16 MB (the stage, then the live copy) at about 1 MB/s |
| Upload | 68 s of request, 85 s in all | 136 s for the 64-file save, further from the access point (a 64 MiB game downloaded at about 300 KB/s in that session) |
| First free-space count at launch | 3.0 s on the screen's thread: a 3.3 s frame | off the screen's thread: the 3.3 s frame is gone |

Typical saves are tens of KB: a 20 KB save (3 files) hashed in about 0.1 s, uploaded in 0.8–1.2 s
and restored in 2.3–2.5 s on the debug EBOOT.

The restore's writes are its cost now: writing the stage and then copying it into the live folder
writes every byte twice. Renaming the staged files into place would halve that; it is not pursued
(see [open questions](#open-questions)). Uploads have shown no gain from 1 MiB reads yet.

The UI changes from the session are in #97 and #98. The PSP's GE left a corner pixel out of the
□ symbol drawn with lines, so button symbols are now drawn pixel by pixel.

### Games sent from RomM (I1)

[The app on a PSP](testing.md#the-app-on-a-psp), 2026-10-12 (row I1), the same PSP-1000: the test
RomM 5.4.0 on the LAN with a 60-ROM library and the 64 MiB payload
(`SKIFF_PAYLOAD_BYTES=67108864 SKIFF_LIBRARY_ROMS=60`), games sent from RomM's web UI (**Install on
device**), `[log] level = debug`. The steps ran on the release EBOOT of `main` at 09a514e, which
claims every 20 s; the last one (the sleep in I1.6) ran on #108's release EBOOT, which claims every
10 s. Design: [Architecture](architecture.md#the-app).

| Step | Result |
|---|---|
| I1.1 Listed in RomM | "Skiff on PSP" listed online (green dot) |
| I1.2 A send from the library | queued on the next claim; header "From RomM: 1 added to Downloads", and RomM says "Added to downloads" |
| I1.3 Sent while Skiff was closed | two sends RomM showed as "Waiting for device" came in one claim right after connecting, before save sync's check, and both installed |
| I1.4 Refusals | the GBA ROM failed with 219 (not a PSP game), the `.zip` with the "not a disc image" reason (iso, cso, zso), an installed game "Already installed"; the header said "not added" |
| I1.5 A send during the 64 MiB download | claimed and queued 32 s into the download, which went on |
| I1.6 Wi-Fi switch off with nothing downloading; sleep and wake | the claim then running timed out silently (103 after 30 s, logged only) and claims paused until the player's next press joined the Wi-Fi again; the claim right after connecting brought the send. After a sleep and wake, the press joined again, and with Games from RomM back On (I1.7 had turned it Off) claims ran every 10 s and the send landed |
| I1.6b Wi-Fi switch off during the download | the claim then running timed out silently (103 after 30 s, logged only); the worker's rejoin failed once (0x80410106) and the module reload worked; the app saw the join about 1 s later, and the next send landed without a press |
| I1.7 Off | `remote_install: false` sent at once, and once per connection after relaunching; RomM stopped listing the PSP; no claims |
| I1.8 Read back | no token outside `config.ini`; the browsing thread's lowest free stack 21,488 bytes, the worker's 20,336 of 32,768; 84 KB of system memory free; frames mean 16 ms, longest 33 ms but for those below |

| Item | Value |
|---|---|
| Empty claim on the kept connection, half an hour idle on the library (92 claims) | 56–300 ms for 83% of them, median 168 ms; five took 0.8–1.6 s and two about 7 s |
| Empty claims over the whole session (138) | median 189 ms; one more of about 7 s while idle between I1.4's sends, and three of 1.9–2.8 s during the 64 MiB download |
| A claim that brought sends (9) | 56–708 ms |
| From the claim to the game queued / reported to RomM | 0.2–1.5 s / 0.4–1.8 s; a refusal reported in 0.1–1.0 s |
| Time between claims | 20.1–22.8 s on the 20 s EBOOT (the interval runs from the end of the last claim), 10.2 s on #108's |
| 64 MiB download with sends claimed during it | about 250 KB/s leaving out the Wi-Fi outage, the same as other runs from that distance |

An empty claim takes about three times a request on a kept connection in the
[TLS](#tls) measurements (48 ms); RomM's side was not timed. The frames over 33 ms came at launch,
when the player queued a game by hand (183 ms) or changed the Games from RomM switch (116–133 ms,
saving `config.ini`), on the frame after waking (250–266 ms), while the worker recovered the Wi-Fi
(93 ms), and once on the first press after waking: 2.6 s, the free-space query of a game's details
on the screen's thread (see [open questions](#open-questions)). Sent games were queued without a
frame over 16 ms, once 50 ms.

Decision (#108): claims every 10 s. With 20 s the maintainer found a send too slow to wait for: it
lands up to one interval and a claim after it is made. 5 s was rejected: twice the claims of 10 s
for 2.5 s less wait on average, and the slow claims would come every few minutes. On the PSP,
10 s was confirmed as fine.

### Emulated systems (R1)

[The app on a PSP](testing.md#the-app-on-a-psp), 2026-12-10 (row R1), the same PSP-1000 with ARK-5:
the maintainer's RomM 5.5.2 over HTTPS on the LAN, whose NES, SNES, GB, GBC and GBA games are all
zipped (no-intro sets); debug EBOOTs of `feat/retro-systems` from 7e5f96b on. Design:
[Adding a platform](adding-a-platform.md),
[Architecture](architecture.md#installers-the-platform-plugin-seam).

| System | Zip → game | Unpacking | Played in |
|---|---|---|---|
| NES | 139 KB → 256 KB | 355 ms | RetroArch |
| SNES | 599 KB → 1 MB | 672 ms | RetroArch |
| SNES | 1.4 MB → 2 MB | 1,636 ms | (not played) |
| GB | 73 KB → 128 KB | 195 ms | Homer's RIN |
| GBC | 291 KB → 1 MB | 635 ms | Homer's RIN |
| GBA | 2.4 MB → 8 MB | 3,904 ms | RetroArch's mGBA core: plays, but slowly |

Unpacking runs at about 2 MB/s of game on the debug (`-O0`) EBOOT: the largest GBA game (32 MB)
would take about 15 s, under the "Unpacking the game" line on the Downloads screen (5e14b87). Each
game landed in `ROMS/<slug>` under its zip's name with the system's extension, with no `.zip`,
`.part` or `.unpack` left, and each emulator opened it from there. Found on the way, and fixed:

- RomM 5.5 sends every provider's raw metadata in a list by default: RetroAchievements' achievement
  lists made a 25-game page of PS1, NES or SNES games 645–815 KB, over the 512 KB cap (204); asked
  without it (`with_provider_metadata=false`), pages are 66–110 KB (f5f5c7e).
- A router dropped the idle PSP after about 3 minutes with no suspend, the access point still
  reading as joined: requests timed out (103) and Retry did nothing, and the network picker refused
  to open (`0x80410405`). A request lost that way now joins afresh and is asked again once
  (bef8bb2, 05ff590).
- RomM listed a SNES zip 3,933 bytes larger than it served: repacked after RomM's scan, the same
  game inside. A zip's size now comes from the response, its game's CRC-32 being the check
  (7e5f96b).
- GBA has no good emulator for `ROMS/gba` on a PSP-1000. Standalone gpSP's file browser cannot
  leave `ms0:/PSP`, so it cannot open `ROMS/`; RetroArch's mGBA core opens it but runs both games
  tried slowly; RetroArch's gpSP core crashed and powered the PSP off. Skiff installs GBA games
  correctly; playing them well needs standalone gpSP to reach them (a per-system folder, if a
  player asks for one).
- The 512 installed games the manifest keeps stay (maintainer, 2026-12-10): a download past it is
  refused with its error and Download all counts what did not fit, real libraries on a PSP stay well
  under it, and 2048 records would cost about 1.2 MB of heap, doubled during Download all, plus
  their parse tree. If it is ever reached, records of variable length fit several times more in the
  same memory.

## Open questions

- ~~**Stalls while browsing.**~~ Answered: the 2.6 s frame was the first free-space query (now at
  launch, #59), and requests to RomM now run on the browsing thread (#67): no frame over 16 ms
  while browsing on 2026-10-10. Left: TLS start (467 ms),
  queueing a download (up to 233 ms) and saving `config.ini` (about 110 ms, after the network
  picker and after pairing) still block a frame, and so does the free-space query a game's details
  make on the screen's thread: 6–10 ms, but 200 ms while a download writes (A2) and 2.6 s on the
  first press after waking (I1).
- **Rejoin failures.** About a third of rejoins failed (0x80410106, 0x80410D16), after a suspend
  or the Wi-Fi switch; reloading the modules straight away would save the 2–7 s a failed rejoin
  costs. Watch the app's logs. On 2026-12-10 (R1) most joins at the maintainer's access point
  failed once or twice with 0x80410106 before one took.
- **Network calls that never return.** Twice during R1 (2026-12-10) something in the network layer
  blocked with no timeout while that access point refused joins: a download that logged nothing for
  two minutes and ignored three cancels (the same job then took 3 s after a relaunch), and a join
  of the app's that neither finished nor timed out in two minutes while the screen kept drawing,
  with a browse request still running at quit. Which call blocks (the name lookup, a TCP connect,
  the TLS handshake, `sceNetApctl*`) is not known: the first run was at `info`; the second has
  only the join's start at `debug`. Next: log each phase of a request and each join poll's state
  at `debug`, and reproduce near the access point's edge.
- **Slow first request.** The 3.3 s first request after joining was seen once and not reproduced;
  watch for it in the app's logs. With 0.2.0 against a real RomM over public HTTPS (2026-10-09),
  the first request after a launch failed only after 4.5 minutes (`SKIFF_ERR_NET_TIMEOUT`), with
  the screen frozen; the retry 24 minutes later took 1 s. The connect and stall timeouts (10 and
  30 s) cannot add up to that; curl's name lookup, which cannot time out on the PSP, can. Lookups
  now go through the firmware's resolver with a timeout, and `[log] level = debug` logs each
  lookup's time (`resolve <host>: <ms> ms`), so the next occurrence names its cause. Not seen again
  on 2026-10-10 (lookups 4–11 ms).
- ~~**Restoring by rename.**~~ Not pursued (maintainer, 2026-10-12): moving folders is not atomic
  on FAT, and the gain is about 8 s on a rare 8 MB save; PPSSPP refuses renames into another
  folder. The question was whether `sceIoRename` moves a file or folder from Skiff's folder into
  `PSP/SAVEDATA/` on a real Memory Stick, and what a rename cut by a sleep or a flat battery
  leaves; it would halve a restore's writes ([save sync](#save-sync-s1)).
- **An emptied save folder.** Step 5 of a restore empties a folder the unit lacks before removing
  it; whether the XMB shows such a folder, if a cut leaves it, as Corrupted Data is not known.
- **`sceIoRmdir` on a full folder.** PPSSPP removes a folder that still holds files; whether the
  PSP does is not known. Skiff empties a folder before removing it either way.
- **Other consoles.** No numbers yet for the PSP-2000, 3000 or Go (64 MB), or for other access
  points.
