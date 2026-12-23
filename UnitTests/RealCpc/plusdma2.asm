; PLUSDMA2 : the program of disquettes_test/PLUSDMA2/PLUSDMA2.DSK (PRI and DMA interrupt positions) as a cartridge
; (plusdma2.cpr), for a 6128 Plus without a working disc drive. plusdma2.bin is PLUSDMA2.BIN of the disc (with its
; AMSDOS header) ; it uses no firmware : it sets the Gate Array (mode 1, ROMs off), the CRTC, the inks and its own
; interrupt RET at #0038, unlocks the ASIC, draws its ruler, then shows the rectangles : red = PRI, green = DMA
; channel 0 alone, yellow = DMA channel 2 (3 channels). The BASIC of the disc only printed this and waited for a key.
; It runs from #8000 : the cartridge copies it there and jumps to it (it switches the cartridge out itself).
; Built by build.sh : rasm plusdma2.asm -o plusdma2 (RASM writes plusdma2.cpr).
   buildcpr
   bank 0
   org #0000
   di
   ld sp,#BFF0
   ld bc,#F782          ; PPI : port A output, port B input (VSYNC), port C output
   out (c),c
   ld bc,#F600
   out (c),c
   ld hl,dma2_code      ; PLUSDMA2.BIN, without its AMSDOS header, to #8000 (its load and run address)
   ld de,#8000
   ld bc,dma2_end-dma2_code
   ldir
   jp #8000

dma2_code:
   incbin 'plusdma2.bin',128,#160
dma2_end:
   assert dma2_end <= #4000
