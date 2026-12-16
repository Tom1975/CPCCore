; P36ASIC : (1) what the ASIC palette holds after a colour written the "old CPC" way (OUT #7Fxx, #40 + n), for the
; 32 hardware colours ; (2) what IN #F7xx gives on the 6128 Plus after each write to the PPI control port.
; (1) asicraster.bin (res/plus/asic.dsk, RASTER) : its bottom bar alternates OUT #7F00 : #40 and #43 on pen 0. The
; photo of the real Plus (res/plus/screesnhots/FromCPC+/asicraster.jpg) shows it blue and pale, Sugarbox grey (#40 ->
; #666) and pastel yellow. The ASIC palette is readable (#6400-#643F) : no colour to judge on a photo.
; Three passes, pen 3 (not shown in mode 2), marker #AA5 written to #6406 before each OUT :
;   A : ASIC unlocked, registers mapped (RMR2 #B8) during the OUT ;
;   B : ASIC unlocked, registers not mapped (RMR2 #A0) during the OUT ;
;   C : ASIC locked during the OUT (registers not mapped).
; Then unlocked, mapped, #6406/#6407 read : shown as GRB (3 hex digits). AA5 : the OUT did not reach the palette.
; (2) asicppi.bin ("ppi control r/w", routine #4DCA) expects #00 after a bit set/reset, #FF after a mode word with
; port A in input, #00 with port A in output ; Sugarbox reads #7F. Port B stays in input, the bits 6 and 7 of port C
; (PSG BDIR/BC1) are never set : no PSG access.
; Included by plusp36.asm (cartridge : the results go to RAM).

p36_run:
   di
   ld bc,#BC00          ; ASIC unlock sequence on the CRTC select port
   ld hl,p36_unlock
   call p36_seq
   ld bc,#7FB8          ; RMR2 : ASIC registers in #4000-#7FFF
   out (c),c
   ld iy,P36_RES
   xor a
   ld (p36_pass),a
.pass:
   xor a
   ld (p36_col),a
.colour:
   ld hl,#0AA5          ; marker
   ld (#6406),hl
   ld a,(p36_pass)
   or a
   jr z,.write
   ld bc,#7FA0          ; B, C : registers not mapped
   out (c),c
   dec a
   jr z,.write
   ld bc,#BC00          ; C : ASIC locked
   ld hl,p36_lock
   call p36_seq
.write:
   ld bc,#7F03          ; pen 3
   out (c),c
   ld a,(p36_col)
   or #40
   out (c),a
   ld bc,#BC00          ; unlocked (again), mapped
   ld hl,p36_unlock
   call p36_seq
   ld bc,#7FB8
   out (c),c
   ld hl,(#6406)
   ld (iy+0),l
   ld (iy+1),h
   inc iy
   inc iy
   ld a,(p36_col)
   inc a
   ld (p36_col),a
   cp 32
   jr c,.colour
   ld a,(p36_pass)
   inc a
   ld (p36_pass),a
   cp 3
   jr c,.pass
   ld bc,#7FA0          ; RMR2 : ASIC registers out
   out (c),c
   ld ix,P36_PPI        ; (2) PPI
   ld hl,p36_ppi_seq
   ld b,#F7
   in a,(c)             ; first : before any write here (the cartridge wrote #82 at its start)
   ld (ix+0),a
   inc ix
.ppi:
   ld a,(hl)
   cp #FF
   jr z,.ppi_end
   out (c),a
   in a,(c)
   ld (ix+0),a
   in a,(c)             ; again, 4 us later
   ld (ix+1),a
   inc ix
   inc ix
   inc hl
   jr .ppi
.ppi_end:
   ld a,#82
   out (c),a
   ld bc,#F600
   out (c),c
   ret

p36_seq:                ; the 17 bytes HL to port BC
   ld d,17
.next:
   ld a,(hl)
   out (c),a
   inc hl
   dec d
   jr nz,.next
   ret

p36_show:
   ld hl,txt_res_p36
   call print_str
   ld iy,P36_RES
   xor a
   ld (p36_pass),a
.pass:
   xor a
   ld (p36_col),a
.row:
   ld a,(p36_pass)      ; "A 40:"
   add a,'A'
   call print_char
   ld a,' '
   call print_char
   ld a,(p36_col)
   or #40
   call print_hex
   ld a,':'
   call print_char
   ld b,16
.val:
   ld a,' '
   call print_char
   ld a,(iy+1)          ; G
   call p36_digit
   ld a,(iy+0)          ; R, B
   call print_hex
   inc iy
   inc iy
   djnz .val
   ld hl,txt_newline
   call print_str
   ld a,(p36_col)
   add a,16
   ld (p36_col),a
   cp 32
   jr c,.row
   ld a,(p36_pass)
   inc a
   ld (p36_pass),a
   cp 3
   jr c,.pass
   ld hl,txt_res_p36b
   call print_str
   ld ix,P36_PPI
   ld a,(ix+0)          ; "--" : the read before any write
   inc ix
   push af
   ld hl,txt_p36_first
   call print_str
   pop af
   call print_hex
   ld hl,p36_ppi_seq
   ld c,1               ; values on the row
.ppi:
   ld a,(hl)
   cp #FF
   ret z
   ld a,c
   cp 8
   jr c,.same
   push hl
   ld hl,txt_newline
   call print_str
   pop hl
   ld c,0
.same:
   inc c
   ld a,' '
   call print_char
   ld a,' '
   call print_char
   ld a,(hl)            ; "82>xx/yy"
   call print_hex
   ld a,'>'
   call print_char
   ld a,(ix+0)
   call print_hex
   ld a,'/'
   call print_char
   ld a,(ix+1)
   call print_hex
   inc ix
   inc ix
   inc hl
   jr .ppi

p36_digit:              ; low nibble of A in hexadecimal
   and 15
   add a,#90
   daa
   adc a,#40
   daa
   jp print_char

; Mode words with port B in input and port C upper in output ; bit set/reset of the bits 0 to 4 of port C only.
p36_ppi_seq: db #82,#00,#01,#82,#92,#00,#01,#92,#07,#06,#09,#08,#83,#93,#82,#FF
p36_unlock: db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#CD,#EE
p36_lock:   db #FF,#00,#FF,#77,#B3,#51,#A8,#D4,#62,#39,#9C,#46,#2B,#15,#8A,#A5,#EE

txt_res_p36:   db "P36 : OUT 7F03,40+N PUIS PALETTE ASIC 6406 EN GRB (AA5 = PAS ECRIT)",13,10
               db "A : ASIC OUVERT ET PROJETE, B : OUVERT NON PROJETE, C : VERROUILLE",13,10,0
txt_res_p36b:  db "PPI : ECRITURE F7 > LECTURE F7 / RELECTURE",13,10,0
txt_p36_first: db "  -->",0

p36_pass  equ #8700
p36_col   equ #8701
P36_RES   equ #9000
P36_PPI   equ #9100
