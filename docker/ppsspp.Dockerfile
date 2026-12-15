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
FROM debian:trixie-slim@sha256:8aa5a7bf5a1955bddbe7d74fcdd0b91ab30e74362a8b73af672b0481b35b44a0 AS base

ARG DEBIAN_FRONTEND=noninteractive
# A snapshot's Release files are past their validity date by design. The grep fails the build if
# the base image stops recording its snapshot, rather than silently installing from the live mirror.
RUN f=/etc/apt/sources.list.d/debian.sources \
 && sed -i -E '/^URIs: /d; s|^# (http://snapshot\.debian\.org/archive/[^ ]+)$|URIs: \1|' "$f" \
 && test "$(grep -c '^URIs: http://snapshot\.debian\.org/archive/' "$f")" -eq "$(grep -c '^Types: ' "$f")" \
 && echo 'Acquire::Check-Valid-Until "false";' > /etc/apt/apt.conf.d/99snapshot

FROM base AS build
ARG PPSSPP_COMMIT=30ac244e064748164c2ea4a135a597761aa1ab63 # v2.0
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      build-essential ca-certificates cmake git libgl1-mesa-dev libglu1-mesa-dev ninja-build python3 \
 && rm -rf /var/lib/apt/lists/*

# Shallow fetch of the pinned commit only; the full history is about a gigabyte.
RUN git init -q /ppsspp \
 && git -C /ppsspp fetch -q --depth 1 https://github.com/hrydgard/ppsspp.git "$PPSSPP_COMMIT" \
 && git -C /ppsspp checkout -q FETCH_HEAD \
 && git -C /ppsspp submodule update --init --recursive --depth 1
# FFmpeg (built from ext/ffmpeg) only serves video and audio playback, which no check EBOOT uses.
# PPSSPP 2.0 requires SDL3 and SDL3_ttf for its desktop frontend, even for the headless target.
# HEADLESS_CROSS builds PPSSPPHeadless alone with no SDL, which upstream supports for any
# headless-only build: --graphics=software, all run_eboot.sh uses, needs no graphics context.
RUN cmake -S /ppsspp -B /ppsspp/build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DHEADLESS=ON \
      -DHEADLESS_CROSS=ON -DUNITTEST=OFF -DUSING_QT_UI=OFF -DUSE_FFMPEG=OFF -DUSE_DISCORD=OFF \
 && cmake --build /ppsspp/build --target PPSSPPHeadless

FROM base
RUN apt-get update \
 && apt-get install -y --no-install-recommends libgl1 libglu1-mesa gdb \
 && rm -rf /var/lib/apt/lists/*
COPY --from=build /ppsspp/build/PPSSPPHeadless /usr/local/bin/PPSSPPHeadless
COPY --from=build /ppsspp/assets /usr/local/share/ppsspp/assets
# PPSSPP 2.0 serves flash0: from a NAND directory, empty unless a firmware is installed, rather than
# from its bundled assets. tests/emulator/run_eboot.sh passes this as --nand, so flash0: holds the
# bundled firmware fonts the UI loads.
ENV SKIFF_PPSSPP_NAND=/usr/local/share/ppsspp/assets
WORKDIR /src
