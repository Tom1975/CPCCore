; P31DMA : does the ASIC DMA make the Z80A wait ? (README.md, P31)
; Roudoudou dma.cpr (res/plus/roudoudou, photo of a real 6128 Plus) : a CPU sequence that writes the PSG through the
; PPI (OUT #F4xx, OUT #F6xx) lasts about 5 us more when a DMA channel executes LOAD in the same line, its end then
; falls on a fixed column. atboot.cpr "Testing Waitstates" (3 channels) : the figure comes ~6 us later than on
; Sugarbox, where the Z80A never waits for the DMA.
; Each measure : PRI on line P31_LINE, HALT (the Z80A then always starts at the same microsecond), the channels of
; the case enabled (LOAD R7,#3F then STOP, on the next HSYNC), d NOPs, OUT (C),0 on the port of the case,
; 95 - d NOPs, then the time left to the VSYNC rise, counted to 1 us with a vernier (a 12 us loop, 0 to 12 NOPs
; before it). Port #FFxx (nobody decodes it) : does the DMA take time from the Z80A even away from the PSG ?
; p31 results : R = 12 * count + vernier, per case and d. Shown : R(no DMA) - R(case), the microseconds the Z80A
; lost ('0'..'9', 'A'.. for 10.., '-' negative).
; Included by plusd.asm (cartridge, CART : the DMA list and the results go to the RAM).
P31_LINE equ 100
P31_DMAX equ 96

p31_run:
   di
   ld hl,p31_list_src   ; the DMA reads the RAM, not the cartridge
   ld de,P31_LIST
   ld bc,4
   ldir
   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,p31_unlock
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
   ld a,P31_LINE
   ld (#6800),a         ; PRI
   im 1
   xor a                ; a first measure : the PRI interrupt is now in step
   ld (p31_dcsr),a
   ld (p31_d),a
   ld (p31_v),a
   ld a,#FF
   ld (p31_port),a
   call p31_measure
   ld ix,p31_cases
   ld iy,P31_RES
.case:
   ld a,(ix+0)
   cp #FF
   jp z,.end
   ld (p31_dcsr),a
   ld a,(ix+1)
   ld (p31_port),a
   xor a
   ld (p31_d),a
.pos:
   xor a
   ld (p31_v),a
   call p31_measure
   ld (p31_c0),hl
   ld a,1
.vernier:
   ld (p31_v),a
   call p31_measure
   ld de,(p31_c0)
   or a
   sbc hl,de
   jr nz,.found
   ld a,(p31_v)
   inc a
   cp 13
   jr c,.vernier
   ld (p31_v),a         ; never : 13
.found:
   ld hl,(p31_c0)       ; R = 12 * count + vernier
   add hl,hl
   add hl,hl
   ld d,h
   ld e,l
   add hl,hl
   add hl,de
   ld a,(p31_v)
   ld e,a
   ld d,0
   add hl,de
   ld (iy+0),l
   ld (iy+1),h
   inc iy
   inc iy
   ld a,(p31_d)
   inc a
   ld (p31_d),a
   cp P31_DMAX
   jr c,.pos
   inc ix
   inc ix
   jp .case
.end:
   xor a
   ld (#6C0F),a
   ld (#6800),a         ; PRI off
   ld bc,#7FA0          ; RMR2 : ASIC registers out
   out (c),c
   ret

; One measure : p31_dcsr, p31_port, p31_d, p31_v. HL = count of the 12 us loop up to the VSYNC rise.
p31_measure:
   push ix
   push iy
   ld hl,P31_LIST       ; each channel starts the list again
   ld (#6C00),hl
   ld (#6C04),hl
   ld (#6C08),hl
   ld a,(p31_v)         ; IY : sled 3, v NOPs
   ld e,a
   ld d,0
   ld hl,p31_sled3_end
   or a
   sbc hl,de
   push hl
   pop iy
   ld a,(p31_d)         ; IX : sled 2, 95 - d NOPs
   cpl
   add a,P31_DMAX
   ld e,a
   ld hl,p31_sled2_end
   or a
   sbc hl,de
   push hl
   pop ix
   ld a,(p31_d)         ; HL : sled 1, d NOPs
   ld e,a
   ld hl,p31_sled1_end
   or a
   sbc hl,de
   ld a,(p31_port)
   ld b,a
   ld c,0
   ld a,(p31_dcsr)
   ei
   halt                 ; PRI : the handler at #0038 is EI : RET
   di                   ; 1   from here, the same microseconds on every measure
   ld (#6C0F),a         ; 4   the channels of the case start on the next HSYNC
   jp (hl)              ; 1
p31_sled1:
   NOPS P31_DMAX - 1
p31_sled1_end:
   out (c),0            ; 4   the access under test
   jp (ix)              ; 2
p31_sled2:
   NOPS P31_DMAX - 1
p31_sled2_end:
   jp (iy)              ; 2
p31_sled3:
   NOPS 12
p31_sled3_end:
   ld b,#F5             ; 2
   ld hl,0              ; 3
.count:                 ; 12 us
   in a,(c)             ; 4
   rra                  ; 1
   jr c,.done           ; 2
   inc hl               ; 2
   jr .count            ; 3
.done:
   xor a
   ld (#6C0F),a
   pop iy
   pop ix
   ret

p31_show:
   ld hl,txt_res_p31
   call print_str
   ld hl,txt_p31_ref    ; R of the reference at d = 0, for the record
   call print_str
   ld hl,(P31_RES)
   call print_dec
   ld ix,p31_names
   ld iy,P31_RES + 2 * P31_DMAX
   ld b,9
.case:
   push bc
   ld hl,txt_newline
   call print_str
   push ix
   pop hl
   call print_str       ; name of the case, 9 characters
   ld de,10
   add ix,de
   ld hl,P31_RES        ; reference : no DMA, port #FFxx
   ld c,0               ; d
.value:
   ld a,c
   cp P31_DMAX / 2
   jr nz,.same_row
   push hl
   ld hl,txt_p31_cont
   call print_str
   pop hl
.same_row:
   ld e,(hl)            ; R reference
   inc hl
   ld d,(hl)
   inc hl
   push hl
   ex de,hl
   ld e,(iy+0)          ; R case
   ld d,(iy+1)
   inc iy
   inc iy
   or a
   sbc hl,de            ; microseconds lost
   ld a,'-'
   jr c,.show
   ld a,h
   or a
   ld a,'*'
   jr nz,.show
   ld a,l
   cp 36
   ld a,'*'
   jr nc,.show
   ld a,l
   cp 10
   jr c,.digit
   add a,'A' - 10
   jr .show
.digit:
   add a,'0'
.show:
   call print_char
   pop hl
   inc c
   ld a,c
   cp P31_DMAX
   jr c,.value
   pop bc
   djnz .case
   ret

   align 2              ; the DMA ignores bit 0 of the address
p31_list_src:  dw #073F, #4020   ; LOAD R7,#3F ; STOP

; DCSR enable, port (high byte) ; the first one is the reference
p31_cases:
   db 0,#FF
   db 1,#FF
   db 3,#FF
   db 7,#FF
   db 1,#F4
   db 3,#F4
   db 7,#F4
   db 1,#F6
   db 3,#F6
   db 7,#F6
   db #FF

p31_names:              ; 9 characters each
   db "FF C0    ",0
   db "FF C0+1  ",0
   db "FF C0-2  ",0
   db "F4 C0    ",0
   db "F4 C0+1  ",0
   db "F4 C0-2  ",0
   db "F6 C0    ",0
   db "F6 C0+1  ",0
   db "F6 C0-2  ",0

p31_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE

txt_res_p31:  db "P31 : US PERDUES PAR LE Z80 (OUT APRES D NOPS, D = 0..95, 48 PAR LIGNE)",13,10,0
txt_p31_ref:  db "REFERENCE (SANS DMA) R0 = ",0
txt_p31_cont: db 13,10,"         ",0

P31_LIST equ #8800
P31_RES  equ #9000
p31_dcsr equ #8700
p31_port equ #8701
p31_d    equ #8702
p31_v    equ #8703
p31_c0   equ #8704
