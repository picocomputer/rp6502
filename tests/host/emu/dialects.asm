; The shape of a program in two dialects, for test_program.c: a loader that is
; always there, boot code that the ROM loads with it, and two dialects that take turns
; in all the memory below, each with a cache where overlays come and go.
.segment LOADER, end=$FF00                      ; always there
dialect: uint8(0)                               ; which dialect is in
greets: uint8(0)                                ; 1 while the greeting shows
reset:  jmp boot.boot_run

.overlay boot, init=rom                         ; just under the loader
.segment BOOT, end=LOADER
boot_run: lda #5
        sta dialect
        rts
.end

.segment PARTS, at=$0000, init=none, in=XRAM
parts:  uint8                                   ; 1 while the parting shows
.region xr_tab, at=$C400, max=$DB00, in=XRAM    ; the tables of the dialect that is in

.overlay hello, init=rom, sentinel=greets, is=1   ; under the boot code
.segment HELLO, end=boot
greeting: .byte "TWO DIALECTS", 0
.end

.overlay parting, init=rom, sentinel=parts, is=1  ; its sentinel is in XRAM
.segment PARTING, end=hello
        .byte "GOODBYE", 0
.end

.for D in (5, 4)
.overlay dialect{D}, sentinel=dialect, is=D
DIALECT = D
.segment ZEROPAGE, at=$0000, max=$E7, init=none
.region  zpcode, at=$E7, max=$0100
.segment LINEBUFS, at=$0200, size=$0200, init=none
.region  frames, at=$0900, end=main             ; the cache
.region  main, end=LOADER, holds=(HEADER, CODE)

.overlay CHRGETZP, in=zpcode                    ; start-up copies it there
.segment CHRCODE
.end

; under main: the start-up code, and later the sound or the music
.overlay startup, in=frames, end=main
.segment INIT
.segment INITFD
.end
.overlay sound, in=frames, end=main, sentinel=snd_in
.segment SSZ
.segment SVZ, init=none
.end
.overlay music, in=frames, end=main, sentinel=snd_in
.segment MSZ
.end

; under the sound: a group at a time
.region  groups, in=frames, end=sound, align=256
.for n, g in enumerate("AB", 1)
.overlay group{g}, in=groups, public=(), sentinel=ov_on, is=n
.segment OV
.end
.end

; at the bottom of the cache: a mode at a time, after the variables of any mode
.segment GVARS, in=frames, init=none
.for n, m in enumerate("ABC", 1)
.overlay mode{m}, in=frames, at=GVARS+sizeof(GVARS), sentinel=g_mode, is=n
.segment DRAW
.end
.end

; in XRAM: the tables of the dialect
.overlay tables, in=xr_tab
.segment TABLE
.end

.include "dialects_basic.asm"                   ; the sources and the .asset lines
.end
.end
