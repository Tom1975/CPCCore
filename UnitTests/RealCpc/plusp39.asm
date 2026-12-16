; PLUSP39 : P39 of README.md (where does the white line of asic_after_lock start and end ?) as a cartridge
; (plusp39.cpr), no firmware, own font (cartio.asm).
; asic_after_lock.bin (res/plus/asic.dsk, AFTERLCK) : PRI at line 50, then the ASIC locked ; its IM 1 handler (JP from
; #0038) sets pen 0 white (OUT #7F00 / OUT #7F4B), waits 128 NOP and sets it black : a white line 2 lines and a few us
; long, in 3 steps. Its main loop is JP $ (3 us) : the interrupt is taken 0, 1 or 2 us late, depending on the start
; (Sugarbox : x = 120, 136 or 152 for the start of the first step). The photo of the real Plus is too distorted to
; settle the position. Here the main loop is HALT (one phase) and sprites draw a ruler next to the line : 1-pixel
; ticks (mode 2 pixels, X magnification 1) every 4 pixels, their height growing from left to right (2, 4 ... 16
; lines) :
;   above the line, ending on the line before the first step : X = 104, 108 ... 132 (start of the first step) ;
;   below the line, from the line after the last step : X = 216, 220 ... 244 (end of the last step).
; Read : which tick the start of the upper step and the end of the lower step fall on (or between which).
; Built by build.sh : rasm plusp39.asm -o plusp39 (RASM writes plusp39.cpr).
CART equ 1
PRI_LINE equ 50
   include 'common.asm'
   buildcpr
   bank 0
   org #0000
   di
   jp cart_start

   org #0038            ; IM 1 : as asic_after_lock (RST #38, JP to the handler)
   jp p39_int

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
   ld bc,#7F00          ; pen 0 : black
   out (c),c
   ld a,#54
   out (c),a
   ld bc,#7F01          ; pen 1 : bright white
   out (c),c
   ld a,#4B
   out (c),a
   ld bc,#7F10          ; border : black
   out (c),c
   ld a,#54
   out (c),a
   ld hl,#C000          ; screen cleared
   ld de,#C001
   ld bc,#3FFF
   ld (hl),0
   ldir
   xor a
   ld (cur_col),a
   ld (cur_row),a
   ld hl,txt_cart
   call print_str

   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,p39_unlock
   ld d,17
.unlock:
   ld a,(hl)
   out (c),a
   inc hl
   dec d
   jr nz,.unlock
   ld bc,#7FB8          ; RMR2 : ASIC registers in #4000-#7FFF
   out (c),c

   ld hl,#4000          ; the 16 sprites : transparent
   ld de,#4001
   ld bc,#0FFF
   ld (hl),0
   ldir
   ld ix,ruler          ; per sprite : X, Y, first row, last row (of the tick, column 0)
   ld iy,#6000          ; sprite registers : X (2), Y (2), magnification (1), 8 bytes a sprite
   ld hl,#4000          ; sprite pixels : 256 bytes a sprite, low nibble
   ld b,16
.sprite:
   push bc
   ld a,(ix+0)
   ld (iy+0),a
   ld a,(ix+1)
   ld (iy+1),a
   ld a,(ix+2)
   ld (iy+2),a
   ld (iy+3),0
   ld (iy+4),%0101      ; X x1 (one mode 2 pixel), Y x1 (one line)
   ld a,(ix+3)          ; first row
   ld c,a
   ld b,(ix+4)          ; number of rows
   ld a,c               ; HL + 16 * first row
   add a,a
   add a,a
   add a,a
   add a,a
   ld e,a
   ld d,0
   push hl
   add hl,de
.tick:
   ld (hl),1            ; colour 1 of the sprites, column 0
   ld de,16
   add hl,de
   djnz .tick
   pop hl
   inc h                ; next sprite : +256
   ld de,5
   add ix,de
   ld de,8
   add iy,de
   pop bc
   djnz .sprite
   ld hl,#0F00          ; sprite colour 1 : green (#6423 = G = F, #6422 = R, B = 0)
   ld (#6422),hl
   ld a,PRI_LINE        ; PRI : interrupt at line 50, as asic_after_lock
   ld (#6800),a
   ld bc,#7FA0          ; RMR2 : registers out, then the ASIC locked, as asic_after_lock
   out (c),c
   ld bc,#BC00
   ld hl,p39_lock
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

; as asic_after_lock #80B1
p39_int:
   push bc
   ld bc,#7F00
   out (c),c
   ld bc,#7F4B
   out (c),c
   defs 128,0
   ld bc,#7F54
   out (c),c
   pop bc
   ei
   reti

; X (word), Y (byte), first row, number of rows of the tick. Above : ticks end on line PRI_LINE (the line before the
; first white step, Sugarbox : the white is on lines 51 to 53) ; below : ticks start on line PRI_LINE + 4.
ruler:
   db 104,0,PRI_LINE-15,14,2
   db 108,0,PRI_LINE-15,12,4
   db 112,0,PRI_LINE-15,10,6
   db 116,0,PRI_LINE-15,8,8
   db 120,0,PRI_LINE-15,6,10
   db 124,0,PRI_LINE-15,4,12
   db 128,0,PRI_LINE-15,2,14
   db 132,0,PRI_LINE-15,0,16
   db 216,0,PRI_LINE+4,0,2
   db 220,0,PRI_LINE+4,0,4
   db 224,0,PRI_LINE+4,0,6
   db 228,0,PRI_LINE+4,0,8
   db 232,0,PRI_LINE+4,0,10
   db 236,0,PRI_LINE+4,0,12
   db 240,0,PRI_LINE+4,0,14
   db 244,0,PRI_LINE+4,0,16

cart_crtc: db 63,40,46,#8E,38,0,25,30,0,7,0,0,#30,0
p39_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE
p39_lock:   db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#A5,#EE

   include 'cartio.asm'

txt_cart: db 13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10
          db "6128 PLUS, PLUSP39.CPR : P39 (LIGNE BLANCHE D'ASIC_AFTER_LOCK).",13,10
          db "TRAITS VERTS (1 POINT, TOUS LES 4 POINTS, DE PLUS EN PLUS LONGS) :",13,10
          db "EN HAUT X=104 A 132, EN BAS X=216 A 244. SUR QUEL TRAIT TOMBENT LE",13,10
          db "DEBUT DE LA MARCHE DU HAUT ET LA FIN DE LA MARCHE DU BAS ?",13,10
          db "PHOTOGRAPHIER DE FACE, DE PRES.",0

cart_end:
   assert cart_end <= #4000

cur_col equ #8600
cur_row equ #8601
