; P35DMA : up to which microsecond before the HSYNC does a write of DCSR start a channel on that HSYNC ? (README.md, P35)
; P32, P33, P34 : the DMA lists and the Z80 code of the Sonic GX bonus stage last on the real Plus what Sugarbox says.
; The game writes DCSR (bank 29 #E21C, LD (#6C0F),A) with its last cycle in the microsecond before the HSYNC rise.
; Sugarbox reads DCSR on the HSYNC rise and starts the channel one line later : the loop of the game lasts 315 lines
; instead of 314, the splits drift and the game crashes. With DCSR read 1 us later, the stage is right.
; Each measure : PRI on line 100, two HALTs in IM 1 (a PRI left pending by the count is taken by the first), IM 2,
; EI, w NOPs (0 to 63 : the whole line), LD (#6C0F),A (channel 2, list INT|STOP), HALT : the DMA INT comes on the
; first HSYNC that took the channel, then the time left to the next VSYNC rise is counted to 1 us (12 us loop +
; vernier, as P31 to P34).
; Shown : R = 12 * count + vernier for w = 0 to 63. R stays the same, then drops by 64 us at the w where the write
; comes too late for the next HSYNC : that w, on the real Plus and in Sugarbox, gives the sampling point.
; Included by plusp35.asm (cartridge : the list, the vectors and the results go to RAM).

p35_run:
   di
   ld hl,p35_list_src   ; the DMA reads the RAM, not the cartridge
   ld de,P35_LIST
   ld bc,2
   ldir
   ld hl,P35_IT         ; IM 2 table, I = #8F : the vectors 0, 2, 4, 6 (IVR = 0) -> p35_irq
   ld b,4
.it:
   ld (hl),p35_irq & #FF
   inc hl
   ld (hl),p35_irq >> 8
   inc hl
   djnz .it
   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,p35_unlock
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
   ld a,100
   ld (#6800),a         ; PRI line 100
   ld a,P35_IT >> 8
   ld i,a
   im 1
   ld iy,P35_RES
   xor a
.case:
   ld (p35_w),a
   xor a                ; a first measure : the PRI interrupt is now in step
   ld (p35_v),a
   call p35_measure
   xor a
   ld (p35_v),a
   call p35_measure
   ld (p35_c0),hl
   ld a,1
.vernier:
   ld (p35_v),a
   call p35_measure
   ld de,(p35_c0)
   or a
   sbc hl,de
   jr nz,.found
   ld a,(p35_v)
   inc a
   cp 13
   jr c,.vernier
   ld (p35_v),a         ; never : 13
.found:
   ld hl,(p35_c0)       ; R = 12 * count + vernier
   add hl,hl
   add hl,hl
   ld d,h
   ld e,l
   add hl,hl
   add hl,de
   ld a,(p35_v)
   ld e,a
   ld d,0
   add hl,de
   ld (iy+0),l
   ld (iy+1),h
   inc iy
   inc iy
   ld a,(p35_w)
   inc a
   cp 64
   jr c,.case
   xor a
   ld (#6C0F),a
   ld (#6800),a         ; PRI off
   im 1
   ld bc,#7FA0          ; RMR2 : ASIC registers out
   out (c),c
   ret

; One measure : p35_w, p35_v. HL = count of the 12 us loop up to the VSYNC rise.
p35_measure:
   push iy              ; the pointer of the results (IY is the sled here)
   ld (p35_sp),sp
   ld hl,P35_LIST       ; channel 2
   ld (#6C08),hl
   ld a,(p35_v)         ; IY : sled, v NOPs
   ld e,a
   ld d,0
   ld hl,p35_sled_end
   or a
   sbc hl,de
   push hl
   pop iy
   ld a,(p35_w)         ; HL : sled, w NOPs before the write of DCSR
   ld e,a
   ld hl,p35_wsled_end
   sbc hl,de            ; carry clear (SBC above gave no borrow)
   ld d,2               ; two HALTs : the count runs with the interrupts off past the PRI line, its interrupt can
   im 1                 ; be pending ; the first HALT takes it (or a PRI), the last one wakes on a PRI line
.halt:
   ei
   halt                 ; PRI : the handler at #0038 is EI : RET
   di                   ; from the last one, the same microseconds on every measure
   dec d
   jr nz,.halt
   ld a,4               ; channel 2
   im 2
   ei                   ; no request is left : the DMA INT is the first one
   jp (hl)
p35_wsled:
   NOPS 63
p35_wsled_end:
   ld (#6C0F),a         ; as the game : the write in the last microsecond of LD (nn),A
   halt
p35_irq:
   di
p35_count:
   jp (iy)
p35_sled:
   NOPS 12
p35_sled_end:
   ld b,#F5
   ld hl,0
.count:                 ; 12 us
   in a,(c)             ; 4
   rra                  ; 1
   jr c,.done           ; 2
   inc hl               ; 2
   jr .count            ; 3
.done:
   ld sp,(p35_sp)       ; the IM 2 acknowledge pushed a PC that is never popped
   xor a
   ld (#6C0F),a
   pop iy
   ret

p35_show:
   ld hl,txt_res_p35
   call print_str
   ld iy,P35_RES
   xor a
.row:
   ld (p35_w),a
   ld l,a               ; "W=nn :"
   ld h,0
   push hl
   ld hl,txt_p35_w
   call print_str
   pop hl
   call print_dec
   ld hl,txt_p35_sep
   call print_str
   ld b,8
.col:
   push bc
   ld l,(iy+0)
   ld h,(iy+1)
   call print_dec
   ld hl,txt_p35_sp
   call print_str
   inc iy
   inc iy
   pop bc
   djnz .col
   ld hl,txt_newline
   call print_str
   ld a,(p35_w)
   add a,8
   cp 64
   jr c,.row
   ret

   align 2              ; the DMA ignores bit 0 of the address
p35_list_src: dw #4030  ; INT|STOP

p35_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE

txt_res_p35: db "P35 : DCSR ECRIT W US APRES LE REVEIL PRI (LIGNE 100), R PAR W (8 PAR RANGEE)",13,10,0
txt_p35_w:   db "W=",0
txt_p35_sep: db " : ",0
txt_p35_sp:  db " ",0

p35_v     equ #8700
p35_c0    equ #8702
p35_sp    equ #8704
p35_w     equ #8706
P35_LIST  equ #8800
P35_IT    equ #8F00
P35_RES   equ #9000
