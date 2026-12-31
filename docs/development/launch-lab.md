# Skiff Launch Lab

This standalone test checks the handoff from a running homebrew application to ARK.
It has no network client, game browser, download worker or access to Skiff's settings.
It only offers four fixed paths and checks the file size, container and CRC-32 against
the build before executing. The synthetic Skiff Offline downloads are never candidates.

## Build and install

Run from the launcher worktree. Replace the sample volume name with the PSP's mount.

```sh
scripts/dev.sh launch-lab
scripts/launch-lab.sh install "/Volumes/PSP 64"
```

The build produces a matched set under `build/lab/card`. Use the installer to copy
only the five verified files. It refuses to merge folders or replace existing targets.
Keep the same build for the session. Repacking the discs can change their timestamps and CRCs.

| File | What to expect in the XMB |
|---|---|
| PSP/GAME/SkiffLaunchLab/EBOOT.PBP | Skiff Launch Lab |
| ISO/SkiffLabISO.iso | Skiff Lab ISO |
| ISO/SkiffLabCSO.cso | Skiff Lab CSO |
| ISO/SkiffLabZSO.zso | Skiff Lab ZSO |
| PSP/GAME/SkiffLabPS1/EBOOT.PBP | Skiff Lab PS1 |

The installer refuses an existing `PSP/SAVEDATA/SLUS98764`. POPS can create that
folder and virtual memory cards on first boot. Back up savedata before testing.
The PS1 program draws directly to the GPU and never writes a save. No firmware
changes, plugins or RomM account are required.

## Hardware checklist

Eject safely and leave USB mode. Record the model, system software, ARK build and
device. On a PSP Go run the test from the device where the lab is installed.

1. Open **Skiff Lab ISO** directly in Game → Memory Stick. Look for the ISO label,
   262144 bytes verified and **SKIFF LAUNCH CHECK OK**. It exits after ten seconds
   or a button press.
2. Open **Skiff Launch Lab**. Record the firmware line and export mask. A full
   profile reads `FF`. On ARK-5 expect SE 5, Inferno 4 and POPS 1. On ARK-4 expect
   SE 4, Inferno 3 and POPS 1. Stop if the probe reports an unexpected profile.
3. Choose the ISO with Up/Down and the console's confirm button. Check that the
   ISO label and success marker appear again. Check where quitting takes you.
4. Repeat the direct XMB and lab tests for CSO and ZSO. Check each label.
5. Start **Skiff Lab PS1** from the XMB. Expect a sailboat with two sails, a coral
   hull and a pulsing bar below it. A static splash alone is insufficient. Use
   HOME → Quit, then repeat through **Skiff Launch Lab** with the PBP selected.
6. On an error, record the screen and collect results before reopening the lab.
   A failed XMB control run needs fixture or firmware investigation first.
   A successful XMB run followed by a lab failure isolates the direct handoff.

```sh
scripts/launch-lab.sh results "/Volumes/PSP 64"
```

The probe overwrites its own `result.txt` at startup. It records the selection,
execution parameters and any returned firmware code. The three PSP targets each
keep their last report in a separate subdirectory of SkiffLaunchLab. An XMB
control run also writes that target's report. Verify the screen for each run.
The PS1 program provides visual confirmation only.

To remove the test, remove only the two new game folders and three images listed
above. Keep all savedata. The installer never edits either existing Skiff installation.

## Execution contracts and limits

The adapter uses the ordinary disc and POPS paths described by ARK-4
[ISO](https://github.com/PSP-Archive/ARK-4/blob/7c03c3735503dc3fad999f4687b890fefef6467d/extras/menus/arkMenu/src/iso.cpp)
and [EBOOT](https://github.com/PSP-Archive/ARK-4/blob/7c03c3735503dc3fad999f4687b890fefef6467d/extras/menus/arkMenu/src/eboot.cpp),
and ARK-5's [VSH controller](https://github.com/PSP-Arkfive/ARK-5/blob/14555ded750776e05b5915a2da2e34586e1f7043/VSHControl/src/virtual_pbp.c)
and [exports](https://github.com/PSP-Arkfive/ARK-5/blob/14555ded750776e05b5915a2da2e34586e1f7043/SystemControl/exports.exp).
The [CFW SDK](https://github.com/pspdev/psp-cfw-sdk/blob/186d295b5d04907934db744bb73bb28c9269fec9/include/systemctrl_se.h)
used by current ARK-5 includes the extra legacy driver enum entry.
No ARK implementation code is linked into the probe.

| Mode | ms0 | ef0 | Key | Argument |
|---|---|---|---|---|
| PSP | 0x123 | 0x125 | umdemu | disc0:/PSP_GAME/SYSDIR/EBOOT.BIN |
| PS1 | 0x144 | 0x155 | pops | full PBP path |

Export bits from low to high represent ARK config, KernelRand, LoadExec, set disc
type, set boot index, set image path, get boot index and get disc type. The check
uses export presence only. It never requests entropy. On immediate PSP failure,
the lab clears its temporary image path and restores the previous boot index and
disc type. The old path getter is kernel-only. Run from ordinary XMB homebrew.

The test-only [PS1 fixture](../../tests/hardware/lab/ps1.py) implements the
[single-disc format](pops.md) using an original R3000 program assembled with
the PSP toolchain, a small PSP loader and a generated boot image. It uses no
firmware files, commercial disc assets or third-party PBP templates.

PPSSPPHeadless 2.0 exercises both device parameter sets, missing and altered
fixture checks, unsupported firmware handling, ISO and CSO execution, and the
decompressed ZSO payload. It rejects the ZSO container before starting the kernel.
The PSP-1000 hardware session reported SE 5, HEN 3, Inferno 4 and POPS 1.
The USB reports show firmware `06060110`, exports `FF` and a POPS handoff via
`0x144` on `ms0:` with 36 argument bytes including the terminator. Each PSP target
reported `disc0:/PSP_GAME/SYSDIR/EBOOT.BIN` and verified 262,144 pattern bytes.
The tester confirmed ISO, CSO and ZSO from Launch Lab, plus the PS1 program from
both the XMB and Launch Lab. On 24 December 2026 the integrated Skiff Launcher
Test passed all four, including the Triangle shortcut, persistence of List
and exit to the XMB. The USB logs included all four handoffs after a repeat of
ZSO. All three PSP programs reported the right label and verified their payload.
PS1 execution was confirmed visually. ARK-4 and PSP Go still need their own
hardware runs. Launch times were not measured.

| Integrated selection | Log format | Local bytes | Observed result |
| --- | ---: | ---: | --- |
| ISO | 1 | 1,841,152 | Disc check OK |
| CSO | 2 | 630,710 | Disc check OK |
| ZSO | 3 | 863,160 | Disc check OK on repeat |
| PS1 | 4 | 1,150,998 | Moving bar under the sailboat |

These tests exercised the diagnostic build offline on `ms0:`. The online handoff
with a live Wi-Fi connection and the failure screen after a returned LoadExec
remain unverified on hardware. See [measurements](home.md#launcher-measurements-24-december-2026).

## Integrated launcher checklist

Keep the verified lab build and its four games. Run the following in this worktree.

```sh
scripts/dev.sh launcher-test
scripts/launcher-test.sh install "/Volumes/PSP 64"
```

The installer verifies the original five hashes and the new package, then exclusively
creates `PSP/GAME/SkiffLauncherTest`. This diagnostic copy has a private manifest,
log and offline configuration. It has no server credentials. Leave it unpaired.
Existing Skiff, Skiff Offline, savedata and game files stay in place.

1. Eject and leave USB mode. Turn WLAN off and start **Skiff Launcher Test**.
   Expect Installed with ISO, CSO, ZSO and PS1. No network picker should appear.
2. Wait ten seconds for a diagnostics sample. Cycle Cards, List and Detailed
   with Triangle → View. Open a title, check Play, then Back. Suspend briefly
   while browsing and check navigation after waking.
3. Choose ISO → Play. Look for its label, check result and exit destination.
   Reopen **Skiff Launcher Test** for CSO and ZSO. Use Triangle → Play for one.
   Check the chosen view persists. Record any returned code before using START.
4. Choose PS1 → Play and check the animated bar. Use HOME → Quit and record
   the destination. Check the original Skiff entries are still present.
5. Reconnect USB. Run `scripts/launcher-test.sh results "/Volumes/PSP 64"`.
   Check launch lines against the observed labels. Compare frame gaps, free
   memory and peak heap at 222 MHz with a matching browsing workload. A previous
   lab report alone cannot prove the latest launch. Keep the four games until
   the session is complete. Remove only `SkiffLauncherTest` to undo this step.

Use [Skiff Field Test](field-test.md) for Wi-Fi, interrupted transfers and
save sync on a disposable server with an isolated save tree. Never launch the
dummy Skiff Offline downloads.
