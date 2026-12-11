# PPSSPPHeadless built from source at a pinned commit. PPSSPP ships no headless binary, so CI caches
# this image (keyed on this file's hash) and rebuilds it only when the pin changes.
#
# Every input is pinned: the Debian base by digest, PPSSPP (and through it, its submodules) by
# commit, and every Debian package by installing from the snapshot.debian.org archive the base image
# was built from, so the same commit always builds the same emulator. Debian's images record that
# snapshot as a comment above each URIs line of debian.sources; pointing apt at it keeps packages
# level with the base (a fixed, older snapshot would need downgrades of whatever security updates the
# base already carries, which apt refuses). A Renovate digest bump therefore moves both together.
# Packages arrive over plain HTTP because the base image has no CA certificates; apt verifies them
# against Debian's signing keys, as on any Debian mirror.
FROM debian:trixie-slim@sha256:a99cfc517144bc59b1978475ec53b46ecabec7e43635402ee5b77cc54cd1b20a AS base

ARG DEBIAN_FRONTEND=noninteractive
# A snapshot's Release files are past their validity date by design. The grep fails the build if
# the base image stops recording its snapshot, rather than silently installing from the live mirror.
RUN f=/etc/apt/sources.list.d/debian.sources \
 && sed -i -E '/^URIs: /d; s|^# (http://snapshot\.debian\.org/archive/[^ ]+)$|URIs: \1|' "$f" \
 && test "$(grep -c '^URIs: http://snapshot\.debian\.org/archive/' "$f")" -eq "$(grep -c '^Types: ' "$f")" \
 && echo 'Acquire::Check-Valid-Until "false";' > /etc/apt/apt.conf.d/99snapshot

FROM base AS build
ARG PPSSPP_COMMIT=fa50bb1976065c4f8b1b47af227d367fe9771555 # v1.20.4
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      build-essential ca-certificates cmake git libgl1-mesa-dev libglu1-mesa-dev libsdl2-dev \
      ninja-build python3 \
 && rm -rf /var/lib/apt/lists/*

# Shallow fetch of the pinned commit only; the full history is about a gigabyte.
RUN git init -q /ppsspp \
 && git -C /ppsspp fetch -q --depth 1 https://github.com/hrydgard/ppsspp.git "$PPSSPP_COMMIT" \
 && git -C /ppsspp checkout -q FETCH_HEAD \
 && git -C /ppsspp -c submodule.ffmpeg.update=none submodule update --init --recursive --depth 1
# On Linux, PPSSPP serves flash0: from a VFS that accepts only plain reads, but sceIoOpen always adds
# PPSSPP's internal "quiet" flag, so every read of flash0: from a program fails (seen with the
# firmware fonts the UI prototype loads; still unfixed upstream as of v1.20.4). Mask the flag. The
# last grep fails the build if the patch no longer applies, so a PPSSPP bump re-checks it.
RUN f=/ppsspp/Core/FileSystems/DirectoryFileSystem.cpp \
 && sed -i '/^int VFSFileSystem::OpenFile/,/^}/ s/if (access != FILEACCESS_READ) {/if ((access \& ~FILEACCESS_PPSSPP_QUIET) != FILEACCESS_READ) {/' "$f" \
 && grep -qF 'if ((access & ~FILEACCESS_PPSSPP_QUIET) != FILEACCESS_READ) {' "$f"
# The ffmpeg submodule (prebuilt media libraries for every platform) is gigabytes and only serves
# video and audio playback, which the self-test never uses; skip it and build without FFmpeg.
RUN cmake -S /ppsspp -B /ppsspp/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DHEADLESS=ON \
      -DUNITTEST=OFF -DUSING_QT_UI=OFF -DUSE_FFMPEG=OFF -DUSE_DISCORD=OFF \
 && cmake --build /ppsspp/build --target PPSSPPHeadless

FROM base
RUN apt-get update \
 && apt-get install -y --no-install-recommends libgl1 libglu1-mesa libsdl2-2.0-0 \
 && rm -rf /var/lib/apt/lists/*
COPY --from=build /ppsspp/build/PPSSPPHeadless /usr/local/bin/PPSSPPHeadless
COPY --from=build /ppsspp/assets /usr/local/share/ppsspp/assets
WORKDIR /src
