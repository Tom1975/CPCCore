; PLUSP43 : P43 of README.md. When, in the line, does the Z80 take the INT of each DMA channel ? (6128 Plus,
; cartridge without firmware : plusp43.cpr)
; P42 (2026-12-23) : when several channels raise their INT on the same HSYNC, the vector always names the highest
; channel : every flag is up when the Z80 acknowledges. In Sugarbox the channels execute their instruction one after
; the other (1 us each, channel 0 first) and the acknowledge falls between them. Here the position of the acknowledge
; is drawn : R6 = 0 (the whole screen is border), the Z80 waits on HALT, and the routine of each DMA vector paints the
; border for 6 us, a fixed time after the acknowledge : channel 0 red, channel 1 green, channel 2 white. IVR = 0 : the
; acknowledge clears the flag of the channel it serves, a flag still up is served after the EI (one stripe after the
; other, highest channel first). PRI changes the case every 36 lines, 6 bands, top to bottom :
;   1 : C0 alone, INT on C0 (reference)       4 : 3 channels, INT on C2 only
;   2 : C2 alone, INT on C2                   5 : 3 channels, INT on the 3
;   3 : 3 channels, INT on C0 only            6 : C0 + C2, INT on both
; Every list : REPEAT 7, INT (or NOP for a channel of the case without INT), NOP, NOP, LOOP, STOP : one stripe every
; 4 lines (the 3 routines of band 5 fit in them).
; Same stripe X in bands 3 and 4 : the 3 channels execute together ; band 4 2 us to the right of band 3 : one after
; the other (Sugarbox).
; Built by build.sh : rasm plusp43.asm -o plusp43 (RASM writes plusp43.cpr).
   include 'common.asm'
   buildcpr
   bank 0
   org #0000
   di
   jp cart_start

   org #0038            ; interrupts are in IM 2 ; just in case
   ei
   ret

cart_start:
   ld sp,#BFF0
   im 1
   ld bc,#7F89          ; Gate Array : mode 1, lower ROM (the cartridge) on, upper ROM off
   out (c),c
   ld bc,#F782          ; PPI : port A output, port B input (VSYNC), port C output
   out (c),c
   ld bc,#F600
   out (c),c
   ld hl,crtc_values    ; CRTC : the firmware values with R6 = 0 : border on the whole screen
   ld bc,#BC00
.crtc:
   out (c),c
   ld a,(hl)
   inc hl
   inc b
   out (c),a
   dec b
   inc c
   ld a,c
   cp 14
   jr nz,.crtc
   ld bc,#7F10          ; pen 16 (border) selected for good : the routines only write colours
   out (c),c
   ld a,#54             ; black
   out (c),a
   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,unlock
   ld d,17
.unlock:
   ld a,(hl)
   out (c),a
   inc hl
   dec d
   jr nz,.unlock
   ld bc,#7FB8          ; RMR2 : ASIC registers in #4000-#7FFF, cartridge page 0 stays the lower ROM
   out (c),c
   ld hl,lists_src      ; the DMA reads the RAM, not the cartridge
   ld de,LISTS
   ld bc,lists_end - lists_src
   ldir
   ld hl,TABLE          ; IM 2 table : every entry on the routine that ignores
   ld b,128
.fill:
   ld (hl),other & #FF
   inc hl
   ld (hl),other >> 8
   inc hl
   djnz .fill
   ld hl,vectors        ; vectors 0, 2, 4, 6 : channel 2, 1, 0, raster (IVR = 0)
   ld de,TABLE
   ld bc,8
   ldir
   xor a
   ld (#6C0F),a         ; DMA stopped
   ld (#6C02),a         ; prescalers 0
   ld (#6C06),a
   ld (#6C0A),a
   ld (#6805),a         ; IVR = 0 : vector bits 7-3 = 0, the acknowledge clears the DMA flag it serves
   ld a,#70
   ld (#6C0F),a         ; INT flags cleared
   ld hl,cases
   ld (CASE_PTR),hl
   ld a,(cases_first)
   ld (#6800),a         ; PRI : the first band
   ld a,TABLE >> 8
   ld i,a
   im 2
   ei
.wait:
   halt
   jr .wait

; PRI (vector 6) : the case of the band that starts on the next line
raster:
   push af
   push bc
   push de
   push hl
   xor a
   ld (#6C0F),a         ; the channels stop
   ld a,#70
   ld (#6C0F),a         ; INT flags cleared
   ld hl,(CASE_PTR)
   ld b,(hl)            ; channels that run
   inc hl
   ld c,(hl)            ; channels that run INT
   inc hl
   ld a,(hl)            ; next PRI
   inc hl
   ld (#6800),a
   ld de,LIST_NOP       ; SAR of each channel : INT or NOP list
   bit 0,c
   jr z,.s0
   ld de,LIST_INT
.s0:
   ld (#6C00),de
   ld de,LIST_NOP
   bit 1,c
   jr z,.s1
   ld de,LIST_INT
.s1:
   ld (#6C04),de
   ld de,LIST_NOP
   bit 2,c
   jr z,.s2
   ld de,LIST_INT
.s2:
   ld (#6C08),de
   ld a,b
   ld (#6C0F),a         ; the channels start on the next HSYNC
   ld a,(hl)            ; last case : back to the first
   or a
   jr nz,.next
   ld hl,cases
.next:
   ld (CASE_PTR),hl
   pop hl
   pop de
   pop bc
   pop af
   ei
   reti

; DMA vectors : the border painted for 6 us, NOPS 8 after the colour is loaded
dma0:
   push bc
   ld bc,#7F4C          ; red
   jr paint
dma1:
   push bc
   ld bc,#7F52          ; bright green
   jr paint
dma2:
   push bc
   ld bc,#7F4B          ; bright white
paint:
   NOPS 8
   out (c),c
   ld c,#54             ; black
   out (c),c
   pop bc
other:
   ei
   reti

vectors: dw dma2, dma1, dma0, raster

; channels that run, channels that run INT, line of the next PRI (the last case points to the first band)
cases_first: db 8
cases:
   db 1,1,44
   db 4,4,80
   db 7,1,116
   db 7,4,152
   db 7,7,188
   db 5,5,8
   db 0

crtc_values: db 63,40,46,#8E,38,0,0,30,0,7,0,0,#30,0
unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE

lists_src:              ; REPEAT 7, INT / NOP, NOP, NOP, LOOP, STOP
   dw #2007, #4010, #4000, #4000, #4001, #4020
   dw #2007, #4000, #4000, #4000, #4001, #4020
lists_end:

cart_end:
   assert cart_end <= #4000

LISTS    equ #8000
LIST_INT equ LISTS
LIST_NOP equ LISTS + 12
CASE_PTR equ #8100
TABLE    equ #8800
