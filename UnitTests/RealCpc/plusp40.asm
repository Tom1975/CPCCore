; PLUSP40 : P40 of README.md, P40 with a second ruler drawn in the screen memory (mode 2 pixels, pen 1, white) at the
; same X as the sprite ticks, as a cartridge (plusp40.cpr), no firmware, own font (cartio.asm).
; P40 on a real Plus (2026-12-16) : the first white step starts on the 4th upper tick (X ~ 116 ; Sugarbox : 5th,
; X = 120) and the last one ends between the 4th and the 5th lower ticks (X ~ 230 ; Sugarbox : 232) : 2 to 4 pixels
; (1/8 to 1/4 us) earlier than Sugarbox, against the sprites. Which is off in Sugarbox : the pen 0 colour or the
; sprites ? The screen ticks (1 pixel, 16 lines, every 4 pixels) stand right above the sprite ticks : upper X = 104
; to 132 on lines 18-33 (sprites 35-50), lower X = 216 to 244 on lines 71-86 (sprites 54-69).
; Read : do the white (screen) ticks continue the green (sprite) ticks, or are they shifted (by how much) ? And as
; P40, where the steps start and end against both rulers.
; Built by build.sh : rasm plusp40.asm -o plusp40 (RASM writes plusp40.cpr).
CART equ 1
PRI_LINE equ 50
   include 'common.asm'
   buildcpr
   bank 0
   org #0000
   di
   jp cart_start

   org #0038            ; IM 1 : as asic_after_lock (RST #38, JP to the handler)
   jp p40_int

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
   ld ix,screen_ruler   ; screen ticks : X, first line ; 16 lines each
   ld a,16
   ld (sr_count),a
.sr_tick:
   ld e,(ix+1)          ; E : line
   ld d,16              ; D : lines left
.sr_line:
   ld a,e               ; HL = #C000 + (line / 8) * 80 + (line % 8) * #800 + X / 8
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
   push hl
   add hl,hl
   add hl,hl            ; * 64
   pop bc
   add hl,bc            ; * 80
   ld a,e
   and 7
   add a,a
   add a,a
   add a,a
   add a,#C0
   add a,h
   ld h,a
   ld a,(ix+0)
   rrca
   rrca
   rrca
   and #1F
   add a,l
   ld l,a
   jr nc,.sr_nc
   inc h
.sr_nc:
   ld a,(ix+0)          ; pixel X % 8 : bit 7 - X % 8
   and 7
   ld b,a
   ld a,#80
   jr z,.sr_or
.sr_shift:
   rrca
   djnz .sr_shift
.sr_or:
   or (hl)
   ld (hl),a
   inc e
   dec d
   jr nz,.sr_line
   inc ix
   inc ix
   ld hl,sr_count
   dec (hl)
   jr nz,.sr_tick

   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,p40_unlock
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
   ld hl,p40_lock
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
p40_int:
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

; X, first line of the screen ticks (16 lines) : right above the sprite ticks
screen_ruler:
   db 104,18, 108,18, 112,18, 116,18, 120,18, 124,18, 128,18, 132,18
   db 216,71, 220,71, 224,71, 228,71, 232,71, 236,71, 240,71, 244,71

cart_crtc: db 63,40,46,#8E,38,0,25,30,0,7,0,0,#30,0
p40_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE
p40_lock:   db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#A5,#EE

   include 'cartio.asm'

txt_cart: db 13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10,13,10
          db "6128 PLUS, PLUSP40.CPR : P40 (P39 + REGLE EN POINTS D'ECRAN).",13,10
          db "TRAITS VERTS = SPRITES, TRAITS BLANCS = ECRAN, MEMES X (TOUS LES 4",13,10
          db "POINTS) : EN HAUT X=104 A 132, EN BAS X=216 A 244. LES BLANCS",13,10
          db "PROLONGENT-ILS LES VERTS ? OU TOMBENT LES MARCHES ?",13,10
          db "PHOTOGRAPHIER DE FACE, DE PRES.",0

cart_end:
   assert cart_end <= #4000

cur_col equ #8600
cur_row equ #8601
sr_count equ #8602
