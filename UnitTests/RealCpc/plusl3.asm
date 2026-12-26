; PLUSL3 : L3 of README.md part 5, the short example of the CRTC LAB as a cartridge (plusl3.cpr), for a 6128 Plus
; without a working disc drive. What does R8 = #00 / #10 / #30 switched within the line show on the CRTC of a Plus ?
;
; Port of example/seethru.asm of https://github.com/lambdamikel/cpc-crtc-lab (commit 70908b5), by Claude &
; LambdaMikel, 2026, GPL-3.0 (see ../res/CrtcLab/LICENSE) : this file is under GPL-3.0 too. The show (from "frame"
; to the end of the 222 lines) is the one of the lab, byte for byte. Changes, for a cartridge without firmware :
; - the cartridge sets the Gate Array, the PPI and the CRTC (firmware values) before the first wait ;
; - wait : the VSYNC is read on port B of the PPI, instead of MC WAIT FLYBACK (#BD19) ;
; - the interrupt routine EI : RET is written at #0038 of the RAM before the cartridge is switched out ;
; - after the 12 seconds, the show starts again, instead of going back to BASIC.
; Built by build.sh : rasm plusl3.asm -o plusl3 (RASM writes plusl3.cpr).
   buildcpr
   bank 0
   org #0000
   di
   jp cart_start

   org #0038            ; while the cartridge is in : EI : RET, as the RAM below gets it
   ei
   ret

cart_start:
   ld sp,#BFF0
   im 1
   ld bc,#7F89          ; Gate Array : mode 1, lower ROM (the cartridge) on, upper ROM off
   out (c),c
   ld bc,#F782          ; PPI : port A output, port B input (VSYNC), port C output
   out (c),c
   ld bc,#F600
   out (c),c
   ld hl,normal         ; CRTC : the values of the firmware (a VSYNC for the first waits)
   call crtc
   ld hl,#C9FB          ; RAM #0038 : EI : RET, for when the cartridge is out
   ld (#0038),hl
   ld hl,show_code      ; the show to #4000, where the lab assembles it
   ld de,#4000
   ld bc,show_size
   ldir
   jp #4000

crtc:   ld bc,#BC00
cr1:    out (c),c : ld a,(hl) : inc hl : inc b : out (c),a : dec b
        inc c : ld a,c : cp 14 : jr nz,cr1
        ret
normal: defb 63,40,46,#8E,38,0,25,30,0,7,0,0,#30,0

show_code:
   org #4000,$
; ---------------------------------------------------------------- seethru.asm, from here
start:  ei
        ld b,25 : call wait
        di
        ld bc,#7F8C : out (c),c          ; ROMs off, mode 0
        ld hl,(#38) : ld (old38),hl
        ld hl,#C9FB : ld (#38),hl        ; interrupt routine: EI : RET
        ld hl,#C000 : ld a,#C0           ; the picture: 128 bytes of colour bars, four times, written before the show
bars:   ld (hl),a : inc l : ld (hl),a : inc l : ld (hl),a : inc l : ld (hl),a : inc hl
        ld d,a : ld a,l : rrca : rrca : and 31 : ld e,a : ld d,0 : push hl : ld hl,cols : add hl,de : ld a,(hl) : pop hl
        bit 1,h : jr z,bars
        ld bc,#7F0F : ld hl,inks+15      ; our own colours
ink:    ld a,(hl) : dec hl : out (c),c : out (c),a : dec c : jp p,ink
        ld hl,regs : call crtc4
        ld b,#F5                         ; wait for the start of the second VSYNC from here
v0:     in a,(c) : rra : jr c,v0
v1:     in a,(c) : rra : jr nc,v1
v2:     in a,(c) : rra : jr c,v2
v3:     in a,(c) : rra : jr nc,v3
        ld bc,#7F9C : out (c),c          ; R52=0: the next interrupt comes 52 lines after the VSYNC
frame:  ei : halt
        di                               ; exact from here on
        defs 3
        ld hl,#0010                      ; H = half, L = full picture
        defs 2
        ld b,74 : djnz $
        defs 2
        ld bc,#BC0C : out (c),c : ld bc,#BD30 : out (c),c
        defs 6
        ld bc,#BC0D : out (c),c : ld bc,#BD00 : out (c),c
        ld b,6 : djnz $
        nop
        ld bc,#BC04 : out (c),c : ld bc,#BD00 : out (c),c                            ; from the next line on: frames of one line
        ld bc,#BC09 : out (c),c : ld bc,#BD00 : out (c),c
        ld bc,#BC08 : out (c),c : ld bc,#BD30 : out (c),c                            ; R8 stays selected
        ld bc,#7F10 : out (c),c : ld bc,#7F4A : out (c),c                            ; colour of the layer = border colour: yellow
        ld bc,#BD10 : out (c),c
        ld de,222*256+#30                ; D = lines, E = solid
        defs 13
; ---------------------------------------------------------------- this is all of it: 64 microseconds, one line
line:   out (c),h                        ; R8=#00: every second byte is border
        defs 8
        out (c),e                        ; R8=#30: border
        defs 8
        out (c),l                        ; R8=#10: picture
        defs 32
        dec d : jp nz,line
; ----------------------------------------------------------------
        ; The video fetches also refresh the RAM, one row per address bits 1-8 : the invisible rest of the picture
        ; fetches another quarter of 512 bytes in every frame.
        ld bc,#BC0D : out (c),c
        ld a,(left) : rrca : rrca : and #C0 : ld b,#BD : out (c),a
        ld b,10 : djnz $
        nop
        ld bc,#BC04 : out (c),c : ld bc,#BD15 : out (c),c                            ; the rest of the 312 lines: 22 rows of 4 lines
        ld bc,#BC09 : out (c),c : ld bc,#BD03 : out (c),c
        defs 2
        ld bc,#BC08 : out (c),c : ld bc,#BD30 : out (c),c                            ; nothing but border there
        ld bc,#7F10 : out (c),c : ld bc,#7F54 : out (c),c
        ld bc,#7F9C : out (c),c
        ld hl,(left) : dec hl : ld (left),hl : ld a,h : or l : jp nz,frame
; ---------------------------------------------------------------- seethru.asm, up to here
        ; Cartridge : 2 s of the normal screen, then the show again
        ld hl,(old38) : ld (#38),hl
        ld hl,normal4 : call crtc4
        ld bc,#7F8D : out (c),c          ; mode 1, ROMs off
        ei : ld b,100 : call wait
        ld hl,600 : ld (left),hl
        jp start

wait:   push bc                          ; B frames : the start of B VSYNCs, read on port B of the PPI
        ld b,#F5
w0:     in a,(c) : rra : jr c,w0
w1:     in a,(c) : rra : jr nc,w1
        pop bc : djnz wait : ret
crtc4:  ld bc,#BC00
c41:    out (c),c : ld a,(hl) : inc hl : inc b : out (c),a : dec b
        inc c : ld a,c : cp 14 : jr nz,c41
        ret
regs:   defb 63,64,51,#8E,21,0,0,7,0,3,0,0,#30,0
normal4: defb 63,40,46,#8E,38,0,25,30,0,7,0,0,#30,0
cols:   defb #C0,#0C,#CC,#30,#F0,#3C,#FC,#03,#C3,#0F,#CF,#33,#F3,#3F,#FF,#C0,#0C,#CC,#30,#F0,#3C,#FC,#03,#C3,#0F,#CF,#33,#F3,#3F,#FF,#C0,#0C
left:   defw 600                         ; 12 seconds
old38:  defw 0
inks:   defb #54,#44,#58,#56,#5C,#46,#5D,#55,#4C,#57,#52,#5F,#4D,#53,#5E,#40
show_size equ $-#4000
   assert show_code+show_size <= #4000
