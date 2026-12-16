; PLUSP38 : P38 of README.md (does the grey #40 = #666 of the "old CPC" palette show blue on the screen ?) as a
; cartridge (plusp38.cpr), no firmware, own font (cartio.asm).
; asicraster.bin (res/plus/asic.dsk, RASTER) alternates OUT #7F00 : #40 and #43 on pen 0 every 4 us. The photo of a
; real Plus (res/plus/screesnhots/FromCPC+/asicraster.jpg) shows the #40 parts blue (R ~ 0, B ~ that of #FF6), but
; P36 read #666 back from the ASIC palette for #40. P38 shows, one character row each, pen 0 (the paper) set :
;   1 : OUT #40, fixed                      (#666)
;   2 : ASIC #6400 = #0666, fixed           (#666)
;   3 : OUT #40 / #43 every 4 us             (asicraster)
;   4 : OUT #40 / #54 every 4 us             (grey / black)
;   5 : ASIC #0666 / #0FF6 every 8 us        (same colours, written to the palette directly)
;   6 : OUT #44, fixed                      (#006, dark blue)
;   7 : OUT #43, fixed                      (#FF6, pastel yellow)
; Blue on 1 and 2 : the monitor (or the analogue output) ; blue only on 3/4 : the fast change ; 5 tells the GA path
; from the ASIC palette itself. The bands follow the labels to a line or two (the calls between them).
; Built by build.sh : rasm plusp38.asm -o plusp38 (RASM writes plusp38.cpr).
CART equ 1
BAND_ROW equ 4          ; character row of band 1 ; one band every other row
   include 'common.asm'
   buildcpr
   bank 0
   org #0000
   di
   jp cart_start

   org #0038            ; interrupts are off ; just in case
   ei
   ret

cart_start:
   ld sp,#BFF0
   im 1
   ld bc,#7F8A          ; Gate Array : mode 2, lower ROM (the cartridge) on, upper ROM off
   out (c),c
   ld bc,#F782          ; PPI : port A output, port B input (VSYNC), port C output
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
   ld hl,p38_unlock
   ld d,17
.unlock:
   ld a,(hl)
   out (c),a
   inc hl
   dec d
   jr nz,.unlock
   ld bc,#7FB8          ; RMR2 : ASIC registers in #4000-#7FFF
   out (c),c
   ld bc,#7F00          ; pen 0 selected for good
   out (c),c

; One frame. Every line loop below lasts 64 us (one NOP = 1 us). The bands start on the character rows of their labels
; (R4 = 38, R7 = 30 : 72 lines from the VSYNC start to the first displayed line).
; The polling of the VSYNC (8 us a turn) leaves the frame up to 8 us late, a different amount each frame : the 4 us
; alternations of the bands would swap from one frame to the next (first version : bands 3, 4, 5 flickered). The
; frame is timed from the Gate Array interrupt 2 HSYNC after the VSYNC start, taken from HALT : same microsecond
; every frame.
frame:
   ld b,#F5
.novs:
   in a,(c)
   rra
   jr c,.novs
.vs:
   in a,(c)
   rra
   jr nc,.vs
   ei
   nop                  ; a request left pending while the interrupts were off is taken here (#0038 : EI, RET)
   halt                 ; the interrupt 2 HSYNC after the VSYNC start
   di
   ld bc,#7F00
   ld e,70+BAND_ROW*8
   call wait_lines

   ld a,#40             ; 1 : OUT #40, fixed
   out (c),a
   ld e,8
   call wait_lines
   call black_row

   ld hl,#0666          ; 2 : ASIC #0666, fixed
   ld (#6400),hl
   ld e,8
   call wait_lines
   ld hl,#0000
   ld (#6400),hl
   ld e,8
   call wait_lines

   ld hl,#4043          ; 3 : #40 / #43 (H then L, as asicraster)
   call alt_out
   call black_row

   ld hl,#4054          ; 4 : #40 / #54
   call alt_out
   call black_row

   ld hl,#0666          ; 5 : ASIC #0666 / #0FF6 every 8 us, over the whole line (unrolled)
   ld de,#0FF6
   repeat 64
   ld (#6400),hl        ; 5 us
   ex de,hl             ; 1
   nop
   nop
   rend
   ld hl,#0000
   ld (#6400),hl
   ld e,8
   call wait_lines

   ld a,#44             ; 6 : OUT #44 (#006), fixed
   out (c),a
   ld e,8
   call wait_lines
   call black_row

   ld a,#43             ; 7 : OUT #43 (#FF6), fixed
   out (c),a
   ld e,8
   call wait_lines
   call black_row
   jp frame

; 8 lines : pen 0 alternates H, L every 4 us, over the whole line (unrolled : no loop, any phase), then black.
alt_out:
   repeat 64
   out (c),h            ; 4 us each
   out (c),l
   rend
   ret

; pen 0 black for 8 lines
black_row:
   ld a,#54
   out (c),a
   ld e,8

; E lines of 64 us
wait_lines:
   defs 60,0
   dec e                ; 1
   jp nz,wait_lines     ; 3
   ret

cart_crtc: db 63,40,46,#8E,38,0,25,30,0,7,0,0,#30,0
p38_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE


   include 'cartio.asm'

txt_cart: db "6128 PLUS, PLUSP38.CPR : P38 (GRIS 40 = 666 A L'ECRAN). PHOTOGRAPHIER.",13,10
          db "FOND (STYLO 0) DE CHAQUE BANDE :",13,10,13,10,13,10
          db "1 OUT 7F00,40 FIXE (666)",13,10,13,10
          db "2 ASIC 6400 = 0666 FIXE",13,10,13,10
          db "3 OUT 40/43 TOUTES LES 4 US (COMME ASICRASTER)",13,10,13,10
          db "4 OUT 40/54 TOUTES LES 4 US (GRIS/NOIR)",13,10,13,10
          db "5 ASIC 0666/0FF6 TOUTES LES 8 US",13,10,13,10
          db "6 OUT 44 FIXE (006, BLEU FONCE)",13,10,13,10
          db "7 OUT 43 FIXE (FF6, JAUNE PASTEL)",0

cart_end:
   assert cart_end <= #4000

cur_col equ #8600
cur_row equ #8601
