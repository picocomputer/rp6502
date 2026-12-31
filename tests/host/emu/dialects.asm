; The shape of a program in two dialects, for test_program.c: a loader that is
; always there, boot code that comes with it, and two dialects that take turns
; in all the memory below, each with a cache where overlays come and go.
.segment LOADER, end=$FF00                      ; always there
dialect: .byte 0                                ; which dialect is in
start:  jmp boot_run
.overlay boot, holds=BOOT, with=LOADER          ; comes with the loader; just under it
.segment BOOT, end=LOADER.start
boot_run: lda #5
        sta dialect
        rts

.for D in (5, 4)
.overlay dialect{D}, loaded=(dialect, D)
DIALECT = D
.segment ZEROPAGE, at=$0000, max=$E7, bss
.region  zpcode, at=$E7, max=$0100
.overlay CHRGETZP, in=zpcode, holds=CHRCODE
.segment LINEBUFS, at=$0200, size=$0200, bss
.region  frames, at=$0900, end=main.start       ; the cache
.region  main, end=LOADER.start, holds=(HEADER, CODE)
.for n, m in enumerate("ABC")
.overlay mode{m}, in=frames, at=frames.start, holds=(GVARS, DRAW{m}), loaded=(g_mode, n + 1)
.end
.overlay startup, in=frames, end=main.start, holds=(INIT, INITFD), with=main
.overlay sound, in=frames, end=main.start, holds=(SSZ, SVZ), loaded=snd_in
.overlay music, in=frames, end=main.start, holds=MSZ, loaded=snd_in
.for n, g in enumerate("AB")
.overlay group{g}, in=frames, end=sound.start, align=256, holds=OV{g}, public=(), loaded=(ov_on, n + 1)
.end
.include "dialects_basic.asm"                   ; the sources and the .asset lines
.end
.end
