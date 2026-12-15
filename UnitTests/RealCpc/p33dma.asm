; P33DMA : does a DMA list count the lines of the VSYNC and of the frame end ? (README.md, P33)
; P32 : from line 10 to line 224, the lists last on the real Plus what Sugarbox says, to the microsecond. In the
; bonus stage of Sonic GX the list of channel 2 starts on line 264 : its PAUSE 16 crosses the VSYNC (lines 272-279)
; and its PAUSE 159 the end of the frame. Sugarbox makes the loop of the game 3 lines too long.
; The CRTC of the game during the measures : R0-R9 = 63,49,51,#8C,38,0,32,34,0,7 (312 lines, VSYNC of 8 lines on
; line 272). Each measure : PRI on line P, two HALTs in IM 1 (a PRI left pending by the count is taken by the
; first), d lines of 64 us, DCSR written (the channel starts on the next
; HSYNC), IM 2, EI, HALT : the DMA INT goes to p33_irq, then the time left to the next VSYNC rise is counted to 1 us
; (12 us loop + vernier, as P31 / P32). A reference (no DMA) counts from the same place.
; Shown per case : R = 12 * count + vernier. Sugarbox and the real Plus must give the same R.
; Included by plusp33.asm (cartridge : the lists, the vector table and the results go to the RAM).

p33_run:
   di
   ld hl,p33_lists_src  ; the DMA reads the RAM, not the cartridge
   ld de,P33_LISTS
   ld bc,p33_lists_end - p33_lists_src
   ldir
   ld hl,P33_IT         ; IM 2 table, I = #8F : the vectors 0, 2, 4, 6 (IVR = 0) -> p33_irq
   ld b,4
.it:
   ld (hl),p33_irq & #FF
   inc hl
   ld (hl),p33_irq >> 8
   inc hl
   djnz .it
   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,p33_unlock
   ld d,17
.unlock:
   ld a,(hl)
   out (c),a
   inc hl
   dec d
   jr nz,.unlock
   ld bc,#7FB8          ; RMR2 : ASIC registers in #4000-#7FFF
   out (c),c
   xor a
   ld (#6C0F),a         ; DMA stopped
   ld (#6C02),a         ; prescalers 0
   ld (#6C06),a
   ld (#6C0A),a
   ld (#6805),a         ; IVR = 0
   ld hl,p33_crtc       ; the CRTC of Sonic GX, bonus stage
   call p33_set_crtc
   ld a,P33_IT >> 8
   ld i,a
   im 1
   ld ix,p33_cases
   ld iy,P33_RES
.case:
   ld a,(ix+0)
   or a
   jr z,.end
   ld (#6800),a         ; PRI of the case
   xor a                ; a first measure : the PRI interrupt is now in step
   ld (p33_v),a
   call p33_measure
   xor a
   ld (p33_v),a
   call p33_measure
   ld (p33_c0),hl
   ld a,1
.vernier:
   ld (p33_v),a
   call p33_measure
   ld de,(p33_c0)
   or a
   sbc hl,de
   jr nz,.found
   ld a,(p33_v)
   inc a
   cp 13
   jr c,.vernier
   ld (p33_v),a         ; never : 13
.found:
   ld hl,(p33_c0)       ; R = 12 * count + vernier
   add hl,hl
   add hl,hl
   ld d,h
   ld e,l
   add hl,hl
   add hl,de
   ld a,(p33_v)
   ld e,a
   ld d,0
   add hl,de
   ld (iy+0),l
   ld (iy+1),h
   inc iy
   inc iy
   ld de,5
   add ix,de
   jr .case
.end:
   xor a
   ld (#6C0F),a
   ld (#6800),a         ; PRI off
   im 1
   ld hl,cart_crtc      ; the CRTC of the cartridge again, for the page of results
   call p33_set_crtc
   ld bc,#7FA0          ; RMR2 : ASIC registers out
   out (c),c
   ret

p33_set_crtc:           ; R0-R9 from HL
   ld e,0
.r:
   ld b,#BC
   out (c),e
   ld b,#BD
   ld a,(hl)
   out (c),a
   inc hl
   inc e
   ld a,e
   cp 10
   jr nz,.r
   ret

; One measure : the case IX (PRI, lines d, DCSR, SAR), p33_v. HL = count of the 12 us loop up to the VSYNC rise.
p33_measure:
   push iy              ; the pointer of the results (IY is the sled here)
   ld (p33_sp),sp
   ld l,(ix+3)          ; the list on the channel of the case (the 3 SAR : only the enabled one runs)
   ld h,(ix+4)
   ld (#6C00),hl
   ld (#6C04),hl
   ld (#6C08),hl
   ld a,(p33_v)         ; IY : sled, v NOPs
   ld e,a
   ld d,0
   ld hl,p33_sled_end
   or a
   sbc hl,de
   push hl
   pop iy
   ld e,(ix+1)          ; d lines
   ld a,(ix+2)          ; DCSR
   ld d,2               ; two HALTs : the count runs with the interrupts off past the PRI line, its interrupt can
   im 1                 ; be pending ; the first HALT takes it (or a PRI), the last one wakes on a PRI line
.halt:
   ei
   halt                 ; PRI : the handler at #0038 is EI : RET
   di                   ; from the last one, the same microseconds on every measure
   dec d
   jr nz,.halt
   inc e                ; 1
.line:                  ; 64 us a line
   dec e                ; 1
   jr z,.go             ; 2 / 3
   NOPS 58
   jr .line             ; 3
.go:
   or a
   jr z,p33_count       ; reference : no DMA
   ld (#6C0F),a         ; the channel starts on the next HSYNC
   im 2
   ei
   halt                 ; the DMA INT : IM 2 -> p33_irq
p33_irq:
   di
p33_count:
   jp (iy)
p33_sled:
   NOPS 12
p33_sled_end:
   ld b,#F5
   ld hl,0
.count:                 ; 12 us
   in a,(c)             ; 4
   rra                  ; 1
   jr c,.done           ; 2
   inc hl               ; 2
   jr .count            ; 3
.done:
   xor a
   ld (#6C0F),a
   ld sp,(p33_sp)       ; the IM 2 acknowledge pushed a PC that is never popped
   pop iy
   ret

p33_show:
   ld hl,txt_res_p33
   call print_str
   ld ix,p33_names
   ld iy,P33_RES
.case:
   ld a,(ix+0)
   or a
   ret z
   push ix
   pop hl
   call print_str       ; name of the case, 24 characters
   ld de,25
   add ix,de
   ld hl,txt_p33_r
   call print_str
   ld l,(iy+0)
   ld h,(iy+1)
   call print_dec
   ld hl,txt_newline
   call print_str
   inc iy
   inc iy
   jr .case

p33_crtc: db 63,49,51,#8C,38,0,32,34,0,7

   align 2              ; the DMA ignores bit 0 of the address
p33_lists_src:
p33_l_p16:   dw #1010, #4030                ; PAUSE 16
p33_l_p30:   dw #101E, #4030                ; PAUSE 30
p33_l_ld16:  dw #073F, #073F, #073F, #073F, #073F, #073F, #073F, #073F
             dw #073F, #073F, #073F, #073F, #073F, #073F, #073F, #073F, #4030   ; 16 x LOAD R7,#3F
p33_l_sonic: dw #1010                       ; the list of Sonic GX (#9C6A), loads on R7 only, PAUSE n = 25
             dw #073F, #073F, #073F, #073F, #073F, #073F
             dw #073F, #073F, #073F, #073F, #073F, #073F
             dw #4000, #073F, #109F, #1019, #4030
p33_lists_end:

L33_P16   equ P33_LISTS + p33_l_p16 - p33_lists_src
L33_P30   equ P33_LISTS + p33_l_p30 - p33_lists_src
L33_LD16  equ P33_LISTS + p33_l_ld16 - p33_lists_src
L33_SONIC equ P33_LISTS + p33_l_sonic - p33_lists_src

; PRI line, d lines, DCSR (0 : reference, 4 : channel 2), list. The DCSR write falls on line PRI + d.
p33_cases:
   db 100,0,0
   dw L33_P16
   db 100,0,4
   dw L33_P16
   db 255,9,0
   dw L33_P16
   db 255,9,4
   dw L33_P16
   db 255,9,4
   dw L33_LD16
   db 255,9,4
   dw L33_SONIC
   db 255,40,0
   dw L33_P30
   db 255,40,4
   dw L33_P30
   db 0

p33_names:              ; 24 characters each
   db "REF LIGNE 100           ",0
   db "PAUSE 16 LIGNE 100      ",0
   db "REF LIGNE 264           ",0
   db "PAUSE 16 LIGNE 264 VSYNC",0
   db "16 LOAD LIGNE 264 VSYNC ",0
   db "SONIC LIGNE 264         ",0
   db "REF LIGNE 295           ",0
   db "PAUSE 30 LIGNE 295 FIN  ",0
   db 0

p33_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE

txt_res_p33: db "P33 : LISTES DMA A TRAVERS LA VSYNC ET LA FIN D'IMAGE (CRTC DE SONIC GX)",13,10,0
txt_p33_r:   db " R=",0

P33_LISTS equ #8800
P33_IT    equ #8F00
P33_RES   equ #9000
p33_v     equ #8700
p33_c0    equ #8702
p33_sp    equ #8704
