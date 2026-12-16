; PLUSP41 : P41 of README.md, as a cartridge (plusp41.cpr), no firmware, own font (cartio.asm).
; P40 on a real Plus (2026-12-16) : the sprites and the screen pixels are in place, the pen 0 colour written by OUT
; changes 2 to 3 mode 2 pixels earlier than in Sugarbox : on the pixel 5 or 6 of the 16 pixel block of the
; microsecond (Sugarbox : 8, the first pixel of the 2nd byte). P41 tells 5 from 6 without reading a position on the
; photo : with pen 1 black, only isolated pen 0 pixels light, blue before the change, yellow after it.
; Raster interrupt line PRI_LINE (ASIC locked, as P40) ; from HALT : one phase. The handler writes pen 0 yellow then
; blue again 7 us later, on 25 lines in a row (64 us a line) : the yellow window starts at X = START (Sugarbox) and
; ends at X = START + 112. Lines BAND + 5 g + 0..3 (g = 0..4) : dots on the pixels X % 8 = k = 3 + g, 6 around the
; start (START - 24 .. START + 23) and 6 around the end (END - 24 .. END + 23) ; one empty line between the groups.
; Change on the pixel c of the block : the start dot X = START - 8 + k is yellow if c <= k, the end one
; X = END - 8 + k if k < c. Yellow dots of the 5 groups (k = 3..7), start / end :
;   c = 5 : 3 3 4 4 4 / 3 3 2 2 2       c = 6 : 3 3 3 4 4 / 3 3 3 2 2       Sugarbox (c = 8) : 3 3 3 3 3 / 3 3 3 3 3
; Read c as the first group with 4 yellow dots at the start (the first with 2 at the end).
; Built by build.sh : rasm plusp41.asm -o plusp41 (RASM writes plusp41.cpr).
CART equ 1
PRI_LINE equ 50
BAND equ PRI_LINE+1     ; first line of the yellow window
START equ 280           ; Sugarbox : X of the first yellow pixel (pixel 8 of a block : a multiple of 8)
END equ START+112
   include 'common.asm'
   buildcpr
   bank 0
   org #0000
   di
   jp cart_start

   org #0038            ; IM 1 : RST #38, JP to the handler
   jp p41_int

cart_start:
   ld sp,#BFF0
   im 1
   ld bc,#7F8A          ; Gate Array : mode 2, lower ROM (the cartridge) on, upper ROM off
   out (c),c
   ld bc,#F782          ; PPI : port A output, port B input, port C output
   out (c),c
   ld bc,#F600
   out (c),c
   ld hl,cart_crtc      ; CRTC : the values of the firmware, screen at #C000
   ld e,0
.crtc:
   ld b,#BC
   out (c),e
   ld b,#BD
   ld a,(hl)
   out (c),a
   inc hl
   inc e
   ld a,e
   cp 14
   jr nz,.crtc
   ld bc,#7F00          ; pen 0 : bright blue
   out (c),c
   ld a,#55
   out (c),a
   ld bc,#7F01          ; pen 1 : black
   out (c),c
   ld a,#54
   out (c),a
   ld bc,#7F10          ; border : black
   out (c),c
   out (c),a
   ld hl,#C000          ; screen : pen 1 everywhere (black)
   ld de,#C001
   ld bc,#3FFF
   ld (hl),#FF
   ldir
   xor a
   ld (cur_col),a
   ld (cur_row),a
   ld hl,txt_cart       ; text : black on blue (pen 0)
   call print_str

   ld c,0               ; C : group g (k = 3 + g)
.group:
   ld a,c               ; E : first line of the group, BAND + 5 g
   add a,a
   add a,a
   add a,c
   add a,BAND
   ld e,a
   ld a,c               ; D : mask, pixel k = 3 + g cleared (bit 7 - k)
   add a,3
   ld b,a
   ld a,#7F
.mask:
   rrca
   djnz .mask
   ld d,a
   ld b,4               ; 4 lines
.line:
   push bc
   call line_address    ; HL : line E, column 0
   push hl
   ld bc,(START-24)/8
   add hl,bc
   call six_dots
   pop hl
   ld bc,(END-24)/8
   add hl,bc
   call six_dots
   inc e
   pop bc
   djnz .line
   inc c
   ld a,c
   cp 5
   jr nz,.group

   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,p41_unlock
   ld d,17
.unlock:
   ld a,(hl)
   out (c),a
   inc hl
   dec d
   jr nz,.unlock
   ld bc,#7FB8          ; RMR2 : ASIC registers in #4000-#7FFF
   out (c),c
   ld a,PRI_LINE        ; PRI : interrupt at line 50, as asic_after_lock
   ld (#6800),a
   ld bc,#7FA0          ; RMR2 : registers out, then the ASIC locked, as P40
   out (c),c
   ld bc,#BC00
   ld hl,p41_lock
   ld d,17
.lock:
   ld a,(hl)
   out (c),a
   inc hl
   dec d
   jr nz,.lock
   ld bc,#7F00          ; pen 0 selected
   out (c),c
   ei
.main:
   halt                 ; one phase : the interrupt is taken on the same microsecond every frame
   jr .main

; HL : 6 bytes, AND D each (one pen 0 pixel a byte)
six_dots:
   ld b,6
.dot:
   ld a,(hl)
   and d
   ld (hl),a
   inc hl
   djnz .dot
   ret

; HL = #C000 + (E / 8) * 80 + (E % 8) * #800. Keeps BC, DE.
line_address:
   push bc
   ld a,e
   rrca
   rrca
   rrca
   and #1F
   ld l,a
   ld h,0
   add hl,hl
   add hl,hl
   add hl,hl
   add hl,hl            ; * 16
   ld b,h
   ld c,l
   add hl,hl
   add hl,hl            ; * 64
   add hl,bc            ; * 80
   ld a,e
   and 7
   add a,a
   add a,a
   add a,a
   add a,#C0
   add a,h
   ld h,a
   pop bc
   ret

; 25 lines : pen 0 yellow (OUT (C),D) for 7 us (OUT 4 + 3 NOP), then blue (OUT (C),E) ; 64 us a line
p41_int:
   push bc
   push de
   push af
   ld bc,#7F00
   out (c),c
   ld de,#4A55          ; D : bright yellow, E : bright blue
   ld a,25
.line:
   out (c),d
   NOPS 3
   out (c),e
   NOPS 49
   dec a
   jr nz,.line
   pop af
   pop de
   pop bc
   ei
   reti

cart_crtc: db 63,40,46,#8E,38,0,25,30,0,7,0,0,#30,0
p41_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE
p41_lock:   db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#A5,#EE

   include 'cartio.asm'

txt_cart: db 13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10
          db "6128 PLUS, PLUSP41.CPR : P41 (POINT 5 OU 6 ?).",13,10
          db "5 GROUPES DE POINTS (HAUT EN BAS), A GAUCHE ET A DROITE.",13,10
          db "COMPTER LES POINTS JAUNES DE CHAQUE GROUPE (6 POINTS).",13,10
          db "PHOTOGRAPHIER DE FACE, DE PRES.",0

cart_end:
   assert cart_end <= #4000

cur_col equ #8600
cur_row equ #8601
