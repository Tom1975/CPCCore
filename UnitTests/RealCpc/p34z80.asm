; P34Z80 : the Z80 side of the Sonic GX bonus stage loop (README.md, P34)
; P32 and P33 : the DMA lists of the game last on the real Plus what Sugarbox says, across the VSYNC and the frame
; end too. Sugarbox makes the loop of the game 3 lines too long : what is left is the Z80 part of the loop. The game
; waits for the DMA INT of channel 2 in a JP (HL) loop (not a HALT) ; its IM 2 vector enters a DEC HL / INC HL sled,
; a head loads the registers, sets the upper ROM (#DF) and the RMR (#7F) ; then k segments of 64 us each (a table in
; RAM : LD IXL,n / LD A,n / JP segment), alternately in RAM and in the cartridge (lower ROM), write SPLT, SSA, SSCR
; (LD (DE),A, LDI) and the ASIC palette (LD SP,#6408 / PUSH) ; a tail selects the upper ROM, writes SAR2, SAR1 and
; DCSR. Sugarbox runs each segment in 256 T exactly.
; The segments here use the same instructions on the same targets (cartridge ROM, RAM, ASIC registers and palette,
; ASIC sprite RAM read) : 31 segments a case, so 1 us more or less a segment gives 31 us.
; Each measure : PRI on line 50, two HALTs in IM 1 (a PRI left pending by the count is taken by the first), the case,
; then the time left to the next VSYNC rise is counted to 1 us (12 us loop + vernier, as P31 / P32 / P33).
; Shown per case : R = 12 * count + vernier. Sugarbox and the real Plus must give the same R.
; Included by plusp34.asm (cartridge : the RAM segment, the tables, the list, the vectors and the results go to RAM).

p34_run:
   di
   ld hl,p34_list_src   ; the DMA reads the RAM, not the cartridge
   ld de,P34_LIST
   ld bc,4
   ldir
   ld hl,p34_segram_src ; the RAM segment
   ld de,P34_SEGRAM
   ld bc,p34_segram_end - p34_segram_src
   ldir
   ld hl,P34_T_ROM      ; the three tables of 31 segments
   xor a
   call p34_build
   ld hl,P34_T_RAM
   ld a,1
   call p34_build
   ld hl,P34_T_ALT
   ld a,2
   call p34_build
   ld hl,P34_DATA       ; source of the LDI
   ld b,0
.data:
   ld (hl),b
   inc hl
   djnz .data
   ld hl,#4200          ; the game : HL on #42xx (ASIC sprite RAM), DE on RAM
   ld (p34_hl),hl
   ld hl,#9501
   ld (p34_de),hl
   ld a,#94
   ld (p34_a),a
   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,p34_unlock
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
   ld a,P34_IT >> 8
   ld i,a
   im 1
   ld ix,p34_cases
   ld iy,P34_RES
.case:
   ld a,(ix+0)
   or a
   jp z,.end
   ld (#6800),a         ; PRI of the case
   ld l,(ix+2)          ; table of the segments
   ld h,(ix+3)
   ld (p34_ix),hl
   ld l,(ix+4)          ; IM 2 vectors (IVR = 0 : 0, 2, 4, 6) of the case
   ld h,(ix+5)
   ld (P34_IT),hl
   ld (P34_IT+2),hl
   ld (P34_IT+4),hl
   ld (P34_IT+6),hl
   ld l,(ix+1)          ; what runs after the PRI
   ld h,0
   add hl,hl
   ld de,p34_go_tab
   add hl,de
   ld a,(hl)
   inc hl
   ld h,(hl)
   ld l,a
   ld (p34_go),hl
   xor a                ; a first measure : the PRI interrupt is now in step
   ld (p34_v),a
   call p34_measure
   xor a
   ld (p34_v),a
   call p34_measure
   ld (p34_c0),hl
   ld a,1
.vernier:
   ld (p34_v),a
   call p34_measure
   ld de,(p34_c0)
   or a
   sbc hl,de
   jr nz,.found
   ld a,(p34_v)
   inc a
   cp 13
   jr c,.vernier
   ld (p34_v),a         ; never : 13
.found:
   ld hl,(p34_c0)       ; R = 12 * count + vernier
   add hl,hl
   add hl,hl
   ld d,h
   ld e,l
   add hl,hl
   add hl,de
   ld a,(p34_v)
   ld e,a
   ld d,0
   add hl,de
   ld (iy+0),l
   ld (iy+1),h
   inc iy
   inc iy
   ld de,6
   add ix,de
   jp .case
.end:
   xor a
   ld (#6C0F),a
   ld (#6800),a         ; PRI off
   im 1
   ld bc,#7FA0          ; RMR2 : ASIC registers out
   out (c),c
   ret

; A table of 31 segments at HL (256 bytes) : entry j = LD IXL,8(j+1) / LD A,#94 / JP segment ; entry 31 : JP p34_tail.
; A = 0 : all in the cartridge, 1 : all in RAM, 2 : RAM first then alternately (as the game).
p34_build:
   ld (p34_mode),a
   ld b,31
   ld c,8
.e:
   call p34_entry_head
   ld de,p34_seg_rom
   ld a,(p34_mode)
   or a
   jr z,.t
   ld de,P34_SEGRAM
   cp 1
   jr z,.t
   bit 0,b              ; b = 31 first : RAM
   jr nz,.t
   ld de,p34_seg_rom
.t:
   ld (hl),e
   inc hl
   ld (hl),d
   inc hl
   ld a,c
   add a,8
   ld c,a
   djnz .e
   call p34_entry_head
   ld (hl),p34_tail & #FF
   inc hl
   ld (hl),p34_tail >> 8
   ret
p34_entry_head:         ; DD 2E c / 3E 94 / C3
   ld (hl),#DD
   inc hl
   ld (hl),#2E
   inc hl
   ld (hl),c
   inc hl
   ld (hl),#3E
   inc hl
   ld (hl),#94
   inc hl
   ld (hl),#C3
   inc hl
   ret

; One measure : p34_go, p34_v. HL = count of the 12 us loop up to the VSYNC rise.
p34_measure:
   push iy              ; the pointer of the results (IY is the sled here)
   push ix              ; the pointer of the cases (the head loads IX)
   ld (p34_sp),sp
   ld hl,P34_LIST       ; channel 2
   ld (#6C08),hl
   ld a,(p34_v)         ; IY : sled, v NOPs
   ld e,a
   ld d,0
   ld hl,p34_sled_end
   or a
   sbc hl,de
   push hl
   pop iy
   ld d,2               ; two HALTs : the count runs with the interrupts off past the PRI line, its interrupt can
   im 1                 ; be pending ; the first HALT takes it (or a PRI), the last one wakes on a PRI line
.halt:
   ei
   halt                 ; PRI : the handler at #0038 is EI : RET
   di                   ; from the last one, the same microseconds on every measure
   dec d
   jr nz,.halt
   ld hl,(p34_go)
   jp (hl)

p34_go_tab: dw p34_count, p34_head, p34_t_halt, p34_t_wait

p34_t_halt:             ; the DMA INT taken from a HALT (as P32 / P33)
   ld a,4
   ld (#6C0F),a         ; channel 2 starts on the next HSYNC
   im 2
   ei
   halt
p34_irq:
   di
   jp p34_count

p34_t_wait:             ; the DMA INT taken from a JP (HL) loop (as the game, bank 29 #F5DB)
   ld a,4
   ld (#6C0F),a
   im 2
   ld hl,p34_wait
   ei
p34_wait:
   jp (hl)
p34_sled_int:           ; vector of "INT JP (HL)" : the sled of the game, then the count
   dec hl
   inc hl
   dec hl
   inc hl
   dec hl
   inc hl
   dec hl
   inc hl
   dec hl
   inc hl
   jr $+2
   jp p34_count
p34_sled_game:          ; vector of "SONIC" : the sled, then the head and the segments
   dec hl
   inc hl
   dec hl
   inc hl
   dec hl
   inc hl
   dec hl
   inc hl
   dec hl
   inc hl
   jr $+2
p34_head:               ; as the game (bank 29 #F5EB-#F609, #9CEA-#9CF4)
   ld a,(p34_a)
   ex af,af'
   ld hl,P34_DATA       ; alternate set : LDI source, DE on #68xx, BC
   ld ix,(p34_ix)
   ld d,#68
   ld bc,#01FF
   exx
   ld b,#B6
   ld hl,(p34_hl)
   ld de,(p34_de)
   dec e
   dec l
   nop
   nop
   ld bc,#DF80          ; upper ROM : cartridge page 0 (the game : #DF99)
   out (c),c
   ld bc,#7F82          ; RMR : mode 2, both ROMs on (the game : #7F81)
   out (c),c
   jp (ix)

p34_seg_rom:            ; a segment in the cartridge (the game : bank 6 #1426), 56 us + 8 of the table
   nop
   inc l
   set 7,l
   inc e
   ld c,(hl)            ; ASIC sprite RAM
   inc l
   exx
   ex af,af'
   ld de,#6801
   ld (de),a            ; SPLT
   inc e
   inc a
   ex af,af'
   ldi                  ; SSA
   ldi
   ld (de),a            ; SSCR
   exx
   ld a,(bc)
   inc b
   ld (de),a            ; RAM
   inc e
   ld a,(bc)
   ld (de),a
   inc e
   ld c,(hl)
   ld a,(bc)
   ld (de),a
   inc e
   dec b
   ld a,(bc)
   ld (de),a
   jp (ix)

p34_segram_src:         ; the segment in RAM (the game : #8000), 56 us + 8 of the table
   nop
   ld sp,#6408          ; ASIC palette, pens 0-3
   ld bc,#0380
   exx
   ex af,af'
   ld e,1
   ld (de),a            ; SPLT
   inc a
   inc e
   ex af,af'
   ldi                  ; SSA
   ldi
   ld bc,#0702
   push bc
   ld (de),a            ; SSCR
   dec b
   push bc
   exx
   push bc
   ld bc,#07C0
   push bc
   ld b,#B6
   jp (ix)
p34_segram_end:

p34_tail:               ; as the game (#9CF6-#9CFB, bank 29 #E20D-#E21C) ; DCSR = 0 here
   ld bc,#DF80
   out (c),c
   jp .t
.t:
   nop
   ld hl,P34_LIST
   ld (#6C08),hl
   ld hl,P34_LIST
   ld (#6C04),hl
   ld a,0
   ld (#6C0F),a

p34_count:
   jp (iy)
p34_sled:
   NOPS 12
p34_sled_end:
   ld b,#F5
   ld hl,0
.count:                 ; 12 us
   in a,(c)             ; 4
   rra                  ; 1
   jr c,.done           ; 2
   inc hl               ; 2
   jr .count            ; 3
.done:
   ld sp,(p34_sp)       ; the IM 2 acknowledge and the palette segment moved SP
   xor a
   ld (#6C0F),a
   ld (#6801),a         ; SPLT, SSA, SSCR back to 0
   ld (#6802),a
   ld (#6803),a
   ld (#6804),a
   ld de,#0000          ; pen 0 black, pen 1 bright white
   ld (#6400),de
   ld de,#0FFF
   ld (#6402),de
   ld bc,#7F8A          ; RMR : mode 2, lower ROM (the cartridge) on, upper ROM off
   out (c),c
   pop ix
   pop iy
   ret

p34_show:
   ld hl,txt_res_p34
   call print_str
   ld ix,p34_names
   ld iy,P34_RES
.case:
   ld a,(ix+0)
   or a
   ret z
   push ix
   pop hl
   call print_str       ; name of the case, 24 characters
   ld de,25
   add ix,de
   ld hl,txt_p34_r
   call print_str
   ld l,(iy+0)
   ld h,(iy+1)
   call print_dec
   ld hl,txt_newline
   call print_str
   inc iy
   inc iy
   jr .case

   align 2              ; the DMA ignores bit 0 of the address
p34_list_src: dw #1010, #4030                ; PAUSE 16, INT|STOP

; PRI line, type (0 : nothing, 1 : head + segments, 2 : DMA INT from HALT, 3 : DMA INT from JP (HL)), table, vector
p34_cases:
   db 50,0
   dw P34_T_ROM, p34_irq
   db 50,1
   dw P34_T_ROM, p34_irq
   db 50,1
   dw P34_T_RAM, p34_irq
   db 50,1
   dw P34_T_ALT, p34_irq
   db 50,2
   dw P34_T_ALT, p34_irq
   db 50,3
   dw P34_T_ALT, p34_sled_int
   db 50,3
   dw P34_T_ALT, p34_sled_game
   db 0

p34_names:              ; 24 characters each
   db "REF LIGNE 50            ",0
   db "31 SEGMENTS ROM         ",0
   db "31 SEGMENTS RAM         ",0
   db "31 SEGMENTS ALTERNES    ",0
   db "INT DMA DEPUIS HALT     ",0
   db "INT DMA DEPUIS JP (HL)  ",0
   db "SONIC : INT+SEGMENTS+FIN",0
   db 0

p34_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE

txt_res_p34: db "P34 : BOUCLE Z80 DU STAGE BONUS DE SONIC GX (PRI LIGNE 50)",13,10,0
txt_p34_r:   db " R=",0

p34_v     equ #8700
p34_c0    equ #8702
p34_sp    equ #8704
p34_go    equ #8706
p34_ix    equ #8708
p34_hl    equ #870A
p34_de    equ #870C
p34_a     equ #870E
p34_mode  equ #870F
P34_LIST  equ #8800
P34_IT    equ #8F00
P34_RES   equ #9000
P34_SEGRAM equ #9800
P34_T_ROM equ #9A00
P34_T_RAM equ #9B00
P34_T_ALT equ #9C00
P34_DATA  equ #9D00
