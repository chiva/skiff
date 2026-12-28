#!/usr/bin/env bash
set -euo pipefail
mkdir -p build/lab
cp tests/hardware/lab/{Makefile,loader.c,pops.S,disc.S,exports.exp} build/lab/
cd build/lab
make
psp-as -EL -march=r3000 -mabi=32 -o disc.o disc.S
psp-objcopy -O binary -j .text disc.o disc.bin
