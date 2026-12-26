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
# 6128 Plus cartridge : P32 (DMA list durations, Sonic GX bonus stage), plusp32.cpr
"$RASM" plusp32.asm -o plusp32
# 6128 Plus cartridge : P33 (DMA lists across the VSYNC and the frame end, Sonic GX), plusp33.cpr
"$RASM" plusp33.asm -o plusp33
# 6128 Plus cartridge : P34 (Z80 side of the Sonic GX bonus stage loop), plusp34.cpr
"$RASM" plusp34.asm -o plusp34
# 6128 Plus cartridge : P35 (when the ASIC samples DCSR before the HSYNC, Sonic GX), plusp35.cpr
"$RASM" plusp35.asm -o plusp35
# 6128 Plus cartridge : P36 (Gate Array colours in the ASIC palette, PPI control port read), plusp36.cpr
"$RASM" plusp36.asm -o plusp36
# 6128 Plus cartridge : P37 (what IN #F7xx reads), plusp37.cpr
"$RASM" plusp37.asm -o plusp37
# 6128 Plus cartridge : res/plus/andy.bin (Plus.DISABLED_andy) without a disc drive, plusandy.cpr
"$RASM" plusandy.asm -o plusandy
# 6128 Plus cartridge : P38 (does the "old CPC" grey #40 = #666 show blue on the screen ?), plusp38.cpr
"$RASM" plusp38.asm -o plusp38
# 6128 Plus cartridge : P39 (the white line of asic_after_lock next to a sprite ruler), plusp39.cpr
"$RASM" plusp39.asm -o plusp39
# 6128 Plus cartridge : P40 (P39 with a screen-memory ruler next to the sprite ruler), plusp40.cpr
"$RASM" plusp40.asm -o plusp40
# 6128 Plus cartridge : P41 (pen 0 colour taken on the pixel 5 or 6 of the block ?), plusp41.cpr
"$RASM" plusp41.asm -o plusp41
# 6128 Plus cartridge : P42 (vector of the DMA INT when several channels ask together), plusp42.cpr
"$RASM" plusp42.asm -o plusp42
# 6128 Plus cartridge : PLUSDMA2 of disquettes_test (plusdma2.bin taken from the disc), plusdma2.cpr
"$RASM" plusdma2.asm -o plusdma2
# 6128 Plus cartridge : L3 of the CRTC LAB (GPL-3.0), plusl3.cpr
"$RASM" plusl3.asm -o plusl3
# 6128 Plus cartridge : P43 (where in the line the Z80 takes the INT of each DMA channel), plusp43.cpr
"$RASM" plusp43.asm -o plusp43
