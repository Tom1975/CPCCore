; P10 : CRTC 1, OUT on #3Fxx / #3Exx (README.md, part 1 bis, P10). A14 = 0 selects the CRTC and A9 = 1 makes the
; access a read for it : it drives the data bus with the register (or the status on #3Exx) while the Z80 drives the
; byte of the OUT. A15 = 0 selects the PAL of the 6128, which takes the byte as a RAM configuration when its bits 7-6
; are 11. Disquettes de test PALA14 / PALA14B (2026-11-19) : OUT #3Fxx,#C4 with R15 selected gives C4 for R15 = #44,
; #C4, #C7, #FF, C0 for R15 = #00, and C4 for #C5 with R15 = #C6 : the bits 0 to 5 are the AND of both drivers.
; Sugarbox (CSig::Out, PROVISIONAL) : bits 0-5 = Z80 AND CRTC, bits 6-7 = Z80. Why only these bits ?
;
; Each row : RAM configuration 'init', CRTC register R selected and written with V (through #BC / #BD), then
; OUT (port high byte P), D. The RAM configuration taken is read back by markers : each 16 KB block of RAM holds its
; number at its offset #3FF0, read at #7FF0 and #FFF0 (C0 : 1/3, C1 : 1/7, C3 : 3/7, C4 to C7 : 4 to 7/3). C2 is
; never asked for (it would page out #8000-#BFFF too). The core runs at #9000, out of #4000-#7FFF which C3 to C7
; page out. Results : p10_res (one byte per row : the configuration, #FF if the markers are not known).
; Included by crtc.asm.

P10_ADDR equ #9000

p10_run:
   di
   ld hl,p10_core
   ld de,P10_ADDR
   ld bc,p10_core_end-p10_core
   ldir
   ld ix,p10_rows
   ld iy,p10_res
.row:
   ld a,(ix+0)          ; port high byte, 0 : end
   or a
   jr z,.end
   ld b,#BC             ; CRTC register R selected, written with V
   ld c,(ix+1)
   out (c),c
   inc b                ; #BD
   ld a,(ix+2)
   out (c),a
   ld d,(ix+0)          ; port
   ld e,(ix+3)          ; data
   ld l,(ix+4)          ; RAM configuration before
   call P10_ADDR        ; H : marker at #7FF0, L : marker at #FFF0
   call p10_decode
   ld (iy+0),a
   inc iy
   ld bc,5
   add ix,bc
   jr .row
.end:
   ld bc,#7FC0
   out (c),c
   ei
   ret

; Configuration from the markers H (#7FF0), L (#FFF0) ; #FF if unknown
p10_decode:
   ld de,p10_marks
   ld c,0
.next:
   ld a,(de)
   cp #FF
   ret z                ; A = #FF
   cp h
   inc de
   jr nz,.skip
   ld a,(de)
   cp l
   jr nz,.skip
   inc de
   ld a,(de)
   ret
.skip:
   inc de
   inc de
   jr .next

; #7FF0, #FFF0, configuration
p10_marks:
   db #B1,#B3,0
   db #B1,#B7,1
   db #B3,#B7,3
   db #B4,#B3,4
   db #B5,#B3,5
   db #B6,#B3,6
   db #B7,#B3,7
   db #FF

; Copied to P10_ADDR : no absolute address inside but the markers. In : L = RAM configuration before (#C0 to #C7),
; D = port high byte, E = byte of the OUT. Out : H = marker at #7FF0, L = marker at #FFF0. Interrupts off.
p10_core:
   ld bc,#7F8D          ; mode 1, both ROMs off : #FFF0 is RAM
   out (c),c
   ld c,#C0             ; markers : C0 gives blocks 1 (#4000) and 3 (#C000)
   out (c),c
   ld a,#B1
   ld (#7FF0),a
   ld a,#B3
   ld (#FFF0),a
   ld c,#C4             ; C4 to C7 : block 4 to 7 at #4000
   ld a,#B4
.mark:
   out (c),c
   ld (#7FF0),a
   inc c
   inc a
   cp #B8
   jr nz,.mark
   ld c,l               ; RAM configuration before
   out (c),c
   ld b,d               ; the OUT : CRTC read and PAL write
   ld c,0
   out (c),e
   ld a,(#7FF0)
   ld h,a
   ld a,(#FFF0)
   ld l,a
   ld bc,#7FC0
   out (c),c
   ret
p10_core_end:

; port high byte, register, value, byte of the OUT, configuration before
p10_rows:
   db #3D,15,#C4,#C4,#C7      ; A9 = 0 : write for the CRTC, no fight (witness)
   db #3F,15,#00,#C4,#C7      ; measured : C0
   db #3F,15,#FF,#C4,#C7      ; measured : C4
   db #3F,15,#3F,#C4,#C7      ; bits 6-7 : #3F
   db #3F,15,#40,#C4,#C7
   db #3F,15,#80,#C4,#C7
   db #3F,15,#BF,#C4,#C7
   db #3F,15,#01,#FF,#C7      ; bits 0-2 read out : #FF AND R15
   db #3F,15,#04,#FF,#C0
   db #3F,15,#06,#FF,#C0
   db #3F,15,#03,#FF,#C0
   db #3F,14,#05,#FF,#C0      ; R14 in place of R15
   db #3F,10,#05,#FF,#C0      ; R10 : not readable on CRTC 1
   db #3E,15,#05,#FF,#C7      ; #3Exx : status register
   db #3E,15,#05,#C4,#C7
   db 0
P10_COUNT equ 15

p10_show:
   ld hl,p10_txt
   call print_str
   ld ix,p10_rows
   ld iy,p10_res
   ld de,p10_sb
   ld b,P10_COUNT
.row:
   push bc
   push de
   ld hl,txt_newline
   call print_str
   ld a,(ix+0)          ; port
   call print_hex
   ld a,'0'
   call print_char
   call print_char
   ld a,' '
   call print_char
   ld a,'R'
   call print_char
   ld l,(ix+1)
   ld h,0
   call print_dec
   ld a,(ix+1)
   cp 10
   ld a,' '
   jr nc,.two
   call print_char
.two:
   call print_char
   ld a,(ix+2)          ; value
   call print_hex
   ld a,' '
   call print_char
   ld a,(ix+3)          ; byte of the OUT
   call print_hex
   ld a,' '
   call print_char
   ld a,(ix+4)          ; before
   call print_hex
   ld hl,p10_txt_arrow
   call print_str
   ld a,(iy+0)
   call p10_conf
   ld a,' '
   call print_char
   call print_char
   pop de
   push de
   ld a,(de)            ; Sugarbox
   call p10_conf
   pop de
   push de
   ld a,(de)
   cp (iy+0)
   jr z,.same
   ld hl,p10_txt_diff
   call print_str
.same:
   pop de
   inc de
   ld bc,5
   add ix,bc
   inc iy
   pop bc
   dec b
   jp nz,.row
   ld hl,p10_txt_end
   jp print_str

; "Cn" for the configuration A, "??" for #FF
p10_conf:
   cp #FF
   jr z,.unknown
   push af
   ld a,'C'
   call print_char
   pop af
   add a,'0'
   jp print_char
.unknown:
   ld a,'?'
   call print_char
   jp print_char

p10_txt:       db 15,2,"P10 : OUT #3FXX/#3EXX, CRTC 1 ET PAL",13,10
               db 15,1,"PORT REG VAL OUT AVANT  VU  SB",0
p10_txt_arrow: db " > ",0
p10_txt_diff:  db 15,3," <>",15,1,0
p10_txt_end:   db 13,10,15,1,"VU : CONFIG RAM PRISE.  SB : SUGARBOX",0

; Sugarbox, one byte per row (configuration)
p10_sb: db 4,0,4,4,0,0,4,1,4,6,3,5,0,0,0

p10_res: ds P10_COUNT
