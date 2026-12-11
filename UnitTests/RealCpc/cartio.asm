; ---------------------------------------------------------------------------------------------------------------
; Text without firmware (cartridges plusc.cpr, plusd.cpr) : mode 2, 80 columns, 25 rows. Codes : 13 column 0, 10 next row, 15,n pen (ignored).
print_str:              ; text HL ending with 0
   ld a,(hl)
   or a
   ret z
   inc hl
   cp 15
   jr nz,.char
   inc hl               ; 15,n : the pen is not used in mode 2
   jr print_str
.char:
   call print_char
   jr print_str

print_char:             ; A, keeps every register
   push af
   push bc
   push de
   push hl
   cp 13
   jr nz,.lf
   xor a
   ld (cur_col),a
   jr .done
.lf:
   cp 10
   jr nz,.glyph
   ld hl,cur_row
   inc (hl)
   jr .done
.glyph:
   cp 32
   jr c,.space
   cp 91
   jr c,.known
.space:
   ld a,32
.known:
   sub 32               ; glyph : font + 8 * (A - 32)
   ld l,a
   ld h,0
   add hl,hl
   add hl,hl
   add hl,hl
   ld de,font
   add hl,de
   ex de,hl             ; DE : glyph
   ld a,(cur_row)       ; screen : #C000 + 80 * row + column
   ld l,a
   ld h,0
   add hl,hl
   add hl,hl
   add hl,hl
   add hl,hl            ; 16 * row
   ld b,h
   ld c,l
   add hl,hl
   add hl,hl            ; 64 * row
   add hl,bc            ; 80 * row
   ld a,(cur_col)
   ld c,a
   ld b,#C0
   add hl,bc
   ld b,8
.row:
   ld a,(de)
   ld (hl),a
   inc de
   ld a,h
   add a,8              ; next pixel line : + #800
   ld h,a
   djnz .row
   ld hl,cur_col
   inc (hl)
   ld a,(hl)
   cp 80
   jr c,.done
   ld (hl),0
   ld hl,cur_row
   inc (hl)
.done:
   pop hl
   pop de
   pop bc
   pop af
   ret

print_dec:              ; HL in decimal, no leading zeros
   ld e,0               ; 1 once a digit is printed
   ld bc,-10000
   call .digit
   ld bc,-1000
   call .digit
   ld bc,-100
   call .digit
   ld bc,-10
   call .digit
   ld e,1
   ld bc,-1
.digit:
   ld a,'0'-1
.sub:
   inc a
   add hl,bc
   jr c,.sub
   sbc hl,bc
   cp '0'
   jr nz,.show
   bit 0,e
   ret z
.show:
   ld e,1
   jp print_char

print_hex:              ; A in hexadecimal, 2 digits
   push af
   rrca
   rrca
   rrca
   rrca
   call .digit
   pop af
.digit:
   and 15
   add a,#90
   daa
   adc a,#40
   daa
   jp print_char

   include 'font.asm'

txt_newline:  db 13,10,0
