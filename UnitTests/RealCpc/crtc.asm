; CRTC : the CRTC tests of README.md, part 1. RUN"CRTC" from realcpc.dsk (built by build.sh).
   include 'common.asm'
   org #4000
   run start
   include 'menucore.asm'
   include 'sync.asm'
   include 'synctest.asm'
   include 'p1last.asm'
   include 'p8vsync.asm'
   include 'p8ter.asm'
   include 'intack.asm'
   include 'ghost2.asm'
   include 'p10pal.asm'

menu_list:
   ld hl,txt_all
   call print_str
   ld a,'1'
   ld hl,txt_crtc1
   call section
   ld hl,txt_tests1
   call print_str
   ld a,'2'
   ld hl,txt_crtc2
   call section
   ld hl,txt_tests2
   jp print_str

; key, test, parameter (A), result page (0 : none)
entries:
   db '0' : dw sync_run : db 0 : dw sync_show
   db '1' : dw p1_run : db 0 : dw p1_show
   db '2' : dw p8_run : db 0 : dw p8_show
   db '3' : dw p8b_run : db 0 : dw p8b_show
   db '4' : dw gh_run : db 0 : dw gh_show
   db '5' : dw p8t_run : db 0 : dw p8t_show
   db '6' : dw ia_run : db 0 : dw ia_show
   db '7' : dw p10_run : db 0 : dw p10_show
   db 'Q' : dw quit : db 0 : dw 0
   db 0

; Texts : 15,n = pen n ; 13,10 = new line. 39 characters at most per line.
menu_name:  db 15,1,"TESTS DU CRTC SUR VRAI CPC",0
txt_all:    db 13,10,15,2,"TOUS LES CRTC",13,10
            db 15,1," 0  SYNC  CALAGE DES PROGRAMMES (HALT)",13,10,13,10,0
txt_crtc1:  db "CRTC 1",0
txt_tests1: db 15,1," 1  P1  ECHANTILLON DERNIERE LIGNE",13,10
            db " 2  P8  COMPTEUR DE LIGNES VSYNC",13,10
            db " 3  P8  BIS : R7 SUR C0, R0=0 PAR US",13,10
            db " 5  P8  TER : R0=0 PENDANT LA VSYNC",13,10
            db " 7  P10 OUT #3FXX : CRTC CONTRE PAL",13,10,13,10,0
txt_crtc2:  db "CRTC 2",0
txt_tests2: db 15,1," 4  VSYNC FANTOME (R2=50, R3L 11-15)",13,10,13,10
            db 15,2,"CRTC 0, 1, 2",13,10
            db 15,1," 6  INT : INSTRUCTION QUI LA PREND",13,10,13,10,0

end:
   ifdef AUTO
   save 'CRTC.BIN',start,end-start,DSK,'calib.dsk'
   else
   save 'CRTC.BIN',start,end-start,DSK,'realcpc.dsk'
   endif
