; PLUSANDY : res/plus/andy.bin (test Plus.DISABLED_andy, absent from asic.dsk) as a cartridge (plusandy.cpr) for a
; 6128 Plus without a working disc drive. andy.bin uses no firmware : it unlocks the ASIC, maps its registers, sets
; mode 0, clears the screen, border #06C, then a PRI on line 1 starts DMA channel 0 (list #8100 : REPEAT 291 / LOOP,
; INT, PAUSE 2, INT, PAUSE 4, INT, PAUSE 8, INT, STOP) ; each DMA interrupt rotates the border colour (RRCA x2 on
; #6420). It writes its own counter at #20C1 : it must run from RAM. The cartridge copies it to #2000 (its load and
; run address), then a trampoline in RAM switches the cartridge out and jumps there.
; Built by build.sh : rasm plusandy.asm -o plusandy (RASM writes plusandy.cpr).
   buildcpr
   bank 0
   org #0000
   di
   ld sp,#BFF0
   ld hl,andy_code      ; andy.bin, without its AMSDOS header, to #2000 (RAM is written under the cartridge)
   ld de,#2000
   ld bc,andy_end-andy_code
   ldir
   ld hl,tramp          ; trampoline to #8800
   ld de,#8800
   ld bc,tramp_end-tramp
   ldir
   jp #8800

tramp:
   ld bc,#7F8C          ; Gate Array : mode 0, lower ROM (the cartridge) off, upper ROM off
   out (c),c
   jp #2000
tramp_end:

andy_code:
   incbin '../res/plus/andy.bin',128
andy_end:
   assert andy_end <= #4000
