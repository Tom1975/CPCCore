#!/bin/sh
# Builds realcpc.dsk : build.sh <path to rasm>
set -e
RASM="${1:-rasm}"
cd "$(dirname "$0")"
rm -f realcpc.dsk
for f in menu crtc ga moniteur fdc plus; do "$RASM" $f.asm -eo; done
# 6128 Plus cartridge, no firmware : plusc.cpr
"$RASM" plusc.asm -o plusc
# 6128 Plus cartridge : P31 (DMA and Z80A waits), plusd.cpr
"$RASM" plusd.asm -o plusd
