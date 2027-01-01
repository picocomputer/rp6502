; Overruns the queue of the OPL2 and underruns the PCM device, and asks the
; attributes that count each. For test_aud.cpp.

.include "sound.inc"

        .xram
        .org $1000
silence: .res   480, 128        ; 10 ms at 48000 Hz
silence_end:
        .segment OPL, at=$F000, type=bss
opl:    .bss    256
        .end

        .org $00
fd:     .res 1

        .org $0200
.struct Answers
first:  .res 2                  ; the attribute, read twice
second: .res 2
set:    .res 2                  ; what a write to it returns
errno:  .res 1                  ; and why
done:   .res 1
.end
overruns:  .res Answers
underruns: .res Answers

.macro ask attribute, answers
        ria_attr_get #attribute
        sta     answers.first
        stx     answers.first+1
        ria_attr_get #attribute
        sta     answers.second
        stx     answers.second+1
        ria_attr_set #0, #attribute
        sta     answers.set
        stx     answers.set+1
        lda     RIA_ERRNO
        sta     answers.errno
        store   answers.done, 1
.end

        .org $0300
; 300 writes to register $40, 4 cycles apart. The queue holds 256.
reset:  xreg    0, 1, 1, opl
        store   RIA_STEP0, 0    ; stays on the register
        store   RIA_ADDR0, <(opl+$40)
        store   RIA_ADDR0+1, >(opl+$40)
.for i in range(300)
        sta     RIA_RW0
.end
        store   RIA_STEP0, 1
        ask     RIA_ATTR_OPL_OVERRUNS, overruns

; The silence plays out within a frame. Three frames later is after it.
        open_file "PCM:48000,8,1", #O_WRONLY
        sta     fd
        write_xram #silence, #size(silence, silence_end), fd
        ldx     #3
frame:  lda     RIA_VSYNC
:       cmp     RIA_VSYNC
        beq     :-
        dex
        bne     frame
        ask     RIA_ATTR_PCM_UNDERRUNS, underruns
        halt
