; P32DMA : how long does a DMA list last, from the write of DCSR to the IM 2 interrupt it raises ? (README.md, P32)
; Sonic GX, bonus stage : a free-running loop (DMA 2 INT -> timed Z80 code -> DCSR -> list of channel 2) must last
; one frame (312 lines). Sugarbox makes it 315 : its list of channel 2 (PAUSE 16, 14 one-line instructions,
; PAUSE 159, PAUSE n, INT|STOP) gives its INT 3 lines later than the frame needs. Which part takes them ?
; Each measure : PRI on line P32_LINE, HALT in IM 1 (the Z80A always starts at the same microsecond), DCSR written
; (the channels of the case start on the next HSYNC), IM 2, EI, HALT : the DMA INT goes to p32_irq (every vector
; of the table points to it, IVR = 0 as in Sonic GX), then the time left to the VSYNC rise is counted to 1 us
; (a 12 us loop, vernier of 0 to 12 NOPs before it, as P31). The reference (no DMA) counts from the PRI HALT.
; Shown per case : R = 12 * count + vernier, and D = R(reference) - R(case), in us : the time from the PRI wake to
; the DMA handler. Sugarbox and the real Plus must give the same D ; a difference of 64 us is one line.
; Included by plusp32.asm (cartridge : the lists, the vector table and the results go to the RAM).
P32_LINE equ 10

p32_run:
   di
   ld hl,p32_lists_src  ; the DMA reads the RAM, not the cartridge
   ld de,P32_LISTS
   ld bc,p32_lists_end - p32_lists_src
   ldir
   ld hl,P32_IT         ; IM 2 table, I = #8F : the vectors 0, 2, 4, 6 (IVR = 0) -> p32_irq
   ld b,4
.it:
   ld (hl),p32_irq & #FF
   inc hl
   ld (hl),p32_irq >> 8
   inc hl
   djnz .it
   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,p32_unlock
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
   ld (#6805),a         ; IVR = 0 : vector bits 7-3 = 0, DMA interrupts cleared by the acknowledge
   ld a,P32_LINE
   ld (#6800),a         ; PRI
   ld a,P32_IT >> 8
   ld i,a
   im 1
   ld ix,p32_cases      ; a first measure : the PRI interrupt is now in step
   xor a
   ld (p32_v),a
   call p32_measure
   ld ix,p32_cases
   ld iy,P32_RES
.case:
   ld a,(ix+0)
   cp #FF
   jr z,.end
   xor a
   ld (p32_v),a
   call p32_measure
   ld (p32_c0),hl
   ld a,1
.vernier:
   ld (p32_v),a
   call p32_measure
   ld de,(p32_c0)
   or a
   sbc hl,de
   jr nz,.found
   ld a,(p32_v)
   inc a
   cp 13
   jr c,.vernier
   ld (p32_v),a         ; never : 13
.found:
   ld hl,(p32_c0)       ; R = 12 * count + vernier
   add hl,hl
   add hl,hl
   ld d,h
   ld e,l
   add hl,hl
   add hl,de
   ld a,(p32_v)
   ld e,a
   ld d,0
   add hl,de
   ld (iy+0),l
   ld (iy+1),h
   inc iy
   inc iy
   ld de,7
   add ix,de
   jr .case
.end:
   xor a
   ld (#6C0F),a
   ld (#6800),a         ; PRI off
   im 1
   ld bc,#7FA0          ; RMR2 : ASIC registers out
   out (c),c
   ret

; One measure : the case IX (DCSR, SAR 0, SAR 1, SAR 2), p32_v. HL = count of the 12 us loop up to the VSYNC rise.
p32_measure:
   push iy              ; the pointer of the results (IY is the sled here)
   ld (p32_sp),sp
   ld l,(ix+1)
   ld h,(ix+2)
   ld (#6C00),hl
   ld l,(ix+3)
   ld h,(ix+4)
   ld (#6C04),hl
   ld l,(ix+5)
   ld h,(ix+6)
   ld (#6C08),hl
   ld a,(p32_v)         ; IY : sled, v NOPs
   ld e,a
   ld d,0
   ld hl,p32_sled_end
   or a
   sbc hl,de
   push hl
   pop iy
   ld a,(ix+0)
   im 1
   ei
   halt                 ; PRI : the handler at #0038 is EI : RET
   di                   ; from here, the same microseconds on every measure
   or a
   jr z,p32_count       ; reference : no DMA
   ld (#6C0F),a         ; the channels of the case start on the next HSYNC
   im 2
   ei
   halt                 ; the DMA INT : IM 2 -> p32_irq
p32_irq:
   di
p32_count:
   jp (iy)
p32_sled:
   NOPS 12
p32_sled_end:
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
   ld sp,(p32_sp)       ; the IM 2 acknowledge pushed a PC that is never popped
   pop iy
   ret

p32_show:
   ld hl,txt_res_p32
   call print_str
   ld ix,p32_names
   ld iy,P32_RES
.case:
   ld a,(ix+0)
   or a
   ret z
   push ix
   pop hl
   call print_str       ; name of the case, 16 characters
   ld de,17
   add ix,de
   ld hl,txt_p32_r
   call print_str
   ld l,(iy+0)
   ld h,(iy+1)
   push hl
   call print_dec
   ld hl,txt_p32_d
   call print_str
   pop de
   ld hl,(P32_RES)      ; D = R(reference) - R(case)
   or a
   sbc hl,de
   call print_dec
   ld hl,txt_p32_us
   call print_str
   inc iy
   inc iy
   jr .case

   align 2              ; the DMA ignores bit 0 of the address
p32_lists_src:
p32_l_int:   dw #4030                       ; INT|STOP : the latency alone
p32_l_p16:   dw #1010, #4030                ; PAUSE 16
p32_l_p200:  dw #10C8, #4030                ; PAUSE 200
p32_l_ld14:  dw #073F, #073F, #073F, #073F, #073F, #073F, #073F
             dw #073F, #073F, #073F, #073F, #073F, #073F, #073F, #4030   ; 14 x LOAD R7,#3F
p32_l_sonic: dw #1010                       ; the list of Sonic GX (#9C6A), loads on R7 only, PAUSE n = 25
             dw #073F, #073F, #073F, #073F, #073F, #073F
             dw #073F, #073F, #073F, #073F, #073F, #073F
             dw #4000, #073F, #109F, #1019, #4030
p32_l_ch1:   dw #1007, #1007, #1007, #1007, #1007, #1007, #1007, #1007, #1007, #1007
             dw #1007, #1007, #1007, #1007, #1007, #1007, #1007, #1007, #1007, #1007
             dw #1007, #1007, #1007, #1007, #1007, #1007, #1007, #1007, #1007, #1007
             dw #4020                       ; 30 x PAUSE 7, STOP : channel 1 busy, no INT
p32_lists_end:

L_INT   equ P32_LISTS + p32_l_int - p32_lists_src
L_P16   equ P32_LISTS + p32_l_p16 - p32_lists_src
L_P200  equ P32_LISTS + p32_l_p200 - p32_lists_src
L_LD14  equ P32_LISTS + p32_l_ld14 - p32_lists_src
L_SONIC equ P32_LISTS + p32_l_sonic - p32_lists_src
L_CH1   equ P32_LISTS + p32_l_ch1 - p32_lists_src

; DCSR, SAR 0, SAR 1, SAR 2 ; the first one is the reference
p32_cases:
   db 0
   dw L_INT, L_INT, L_INT
   db 4
   dw L_INT, L_INT, L_INT
   db 4
   dw L_INT, L_INT, L_P16
   db 4
   dw L_INT, L_INT, L_P200
   db 4
   dw L_INT, L_INT, L_LD14
   db 4
   dw L_INT, L_INT, L_SONIC
   db 6
   dw L_INT, L_CH1, L_SONIC
   db 1
   dw L_SONIC, L_INT, L_INT
   db 2
   dw L_INT, L_SONIC, L_INT
   db #FF

p32_names:              ; 16 characters each
   db "REFERENCE       ",0
   db "C2 INT          ",0
   db "C2 PAUSE 16     ",0
   db "C2 PAUSE 200    ",0
   db "C2 14 LOAD      ",0
   db "C2 SONIC        ",0
   db "C2 SONIC + C1   ",0
   db "C0 SONIC        ",0
   db "C1 SONIC        ",0
   db 0

p32_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE

txt_res_p32: db "P32 : DUREE D'UNE LISTE DMA, DE L'ECRITURE DE DCSR A L'INTERRUPTION IM 2",13,10,0
txt_p32_r:   db " R=",0
txt_p32_d:   db "  D=",0
txt_p32_us:  db " US",13,10,0

P32_LISTS equ #8800
P32_IT    equ #8F00
P32_RES   equ #9000
p32_v     equ #8700
p32_c0    equ #8702
p32_sp    equ #8704
