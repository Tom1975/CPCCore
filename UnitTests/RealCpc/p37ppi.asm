; P37PPI : what IN #F7xx reads on the 6128 Plus (README.md, P37).
; P36 : IN #F7 gave #00 after every write with port A in output and #FF with port A in input, bit set/reset
; included ; the 8255 clears its output latches on a mode word. Hypothesis : the read multiplexer of the ASIC PPI
; selects port A for A9 A8 = 11 (the control register is not readable). Here port A holds other values.
; Port C stays #00 (PSG inactive) ; port B in input.
; Each case : the writes, then IN #F4 and IN #F7 shown as "F4/F7".
;   1-6 : mode #82, OUT #F4,v (v = #00 #5A #A5 #FF #01 #80) ;
;   7   : mode #82, OUT #F4,#5A, OUT #F7,#07 (set bit 3 of port C), OUT #F7,#06 (reset it) ;
;   8   : mode #82, OUT #F4,#5A, then mode #82 again (the latch is cleared ?) ;
;   9   : mode #92 (port A in input, PSG inactive : bus undriven), OUT #F4,#5A ;
;   10  : then mode #82 : is the #5A written in input kept in the latch ?
; Sugarbox (before any change) : #7F for every F7.
; Included by plusp37.asm.

p37_run:
   di
   ld iy,P37_RES
   ld hl,p37_vals
   ld e,6
.v:
   ld bc,#F782
   out (c),c
   ld b,#F4
   ld a,(hl)
   out (c),a
   call p37_read
   inc hl
   dec e
   jr nz,.v
   ld bc,#F782          ; 7
   out (c),c
   ld bc,#F45A
   out (c),c
   ld bc,#F707
   out (c),c
   ld bc,#F706
   out (c),c
   call p37_read
   ld bc,#F782          ; 8
   out (c),c
   ld bc,#F45A
   out (c),c
   ld bc,#F782
   out (c),c
   call p37_read
   ld bc,#F792          ; 9
   out (c),c
   ld bc,#F45A
   out (c),c
   call p37_read
   ld bc,#F782          ; 10
   out (c),c
   call p37_read
   ld bc,#F782
   out (c),c
   ld bc,#F600
   out (c),c
   ret

p37_read:               ; IN #F4, IN #F7 to (IY)
   ld b,#F4
   in a,(c)
   ld (iy+0),a
   ld b,#F7
   in a,(c)
   ld (iy+1),a
   inc iy
   inc iy
   ret

p37_show:
   ld hl,txt_res_p37
   call print_str
   ld iy,P37_RES
   ld c,1
.case:
   ld a,c
   cp 11
   ret nc
   ld l,a
   ld h,0
   push bc
   call print_dec
   ld a,':'
   call print_char
   ld a,(iy+0)
   call print_hex
   ld a,'/'
   call print_char
   ld a,(iy+1)
   call print_hex
   ld a,' '
   call print_char
   ld a,' '
   call print_char
   pop bc
   inc iy
   inc iy
   inc c
   ld a,c
   cp 6
   jr nz,.case
   ld hl,txt_newline
   call print_str
   jr .case

p37_vals: db #00,#5A,#A5,#FF,#01,#80

txt_res_p37: db "P37 : CAS:F4/F7 (1-6 PORT A SORTIE 00 5A A5 FF 01 80, 7 SET/RESET, 8 MODE 82,",13,10
             db "9 PORT A ENTREE + 5A, 10 RETOUR SORTIE)",13,10,0

P37_RES   equ #9000
