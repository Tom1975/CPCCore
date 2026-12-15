; PLUSP32 : P32 of README.md (how long a DMA list lasts up to its IM 2 interrupt, Sonic GX bonus stage) as a
; cartridge (plusp32.cpr), built as plusd.cpr : no firmware, the cartridge starts at #0000 and prints with its own
; font (cartio.asm). P32 takes a few seconds ; the reset button runs it again.
; Built by build.sh : rasm plusp32.asm -o plusp32 (RASM writes plusp32.cpr).
CART equ 1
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
   ld hl,txt_wait
   call print_str
   call p32_run
   call p32_show
   ld hl,txt_cart_end
   call print_str
.stop:
   di
   halt
   jr .stop

cart_crtc: db 63,40,46,#8E,38,0,25,30,0,7,0,0,#30,0

   include 'p32dma.asm'

   include 'cartio.asm'

txt_cart:     db "6128 PLUS SUR VRAI CPC, CARTOUCHE PLUSP32.CPR : P32 (DUREE DES LISTES DMA, SONIC GX)",13,10,0
txt_wait:     db "MESURE EN COURS...",13,10,0
txt_cart_end: db 13,10,"TERMINE. PHOTOGRAPHIER L'ECRAN.",0

cart_end:
   assert cart_end <= #4000

cur_col equ #8600
cur_row equ #8601
