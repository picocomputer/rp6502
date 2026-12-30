; A picture, and two levels that are loaded when they are needed.

.include "rp6asm.inc"

.xram
        * = $1000
picture: .byte file("picture.bin")
picture_end:
.end

.segment ZEROPAGE, at=$00, bss
target: .bss 2
fd:     .bss 1

.region level, at=$4000, max=$6000      ; the levels take turns here
.overlay castle, in=level, holds=CASTLE
.overlay cave, in=level, holds=CAVE

        * = IRQ_VECTOR
        .word ignore

.segment CODE, at=$0200
.macro enter name               ; loads a level and calls it
        ldx #size(text, text_end) - 1
@push:  lda text,x              ; the end of the name goes first
        sta RIA_XSTACK
        dex
        bpl @push
        jsr load
        jsr level.start
        bra done
text:   .byte "ROM:", name
text_end:
done:
.end

start:  enter "castle"
        enter "cave"
        stz RIA_A
        stz RIA_X
        lda #ria_exit.op
        sta RIA_OP
ignore: rti

load:   lda #1                  ; only to read; the name is on XSTACK
        sta RIA_A
        lda #open_file.op
        sta RIA_OP
        jsr RIA_SPIN
        sta fd
        lda #<level.start
        sta target
        lda #>level.start
        sta target+1
@more:  lda #128                ; bytes to read at a time
        sta RIA_XSTACK
        lda fd
        sta RIA_A
        lda #read_xstack.op
        sta RIA_OP
        jsr RIA_SPIN
        tax                     ; how many came
        beq @close
        ldy #0
@copy:  lda RIA_XSTACK
        sta (target),y
        iny
        dex
        bne @copy
        tya
        clc
        adc target
        sta target
        bcc @more
        inc target+1
        bra @more
@close: lda fd
        sta RIA_A
        lda #close_file.op
        sta RIA_OP
        jmp RIA_SPIN

show:   ldy #0                  ; prints the text at target
@loop:  lda (target),y
        beq @done
:       bit RIA_READY
        bpl :-
        sta RIA_TX
        iny
        bne @loop
@done:  rts

.macro say text
        lda #<string
        sta target
        lda #>string
        sta target+1
        jmp show
string: .byte text, 0
.end

.segment CASTLE
        say "A castle.\n"
        .res 300                ; more than one read

.segment CAVE
        nop
        say "A cave.\n"

.asset "castle", castle
.asset "cave", cave
