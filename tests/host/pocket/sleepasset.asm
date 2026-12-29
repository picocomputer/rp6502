; Reads its asset over and over through ROM:, while a machine sleeps and wakes,
; or is reset (test_mister.cpp). Each line of the asset has the letter A on
; it, and a pass that finds another letter at the start says so. There is a dot
; for every 256 passes, and a line for every 4096.

.include "test.inc"

MARK    = 4                     ; the letters at the start of a line
CHUNK   = 64

.asset "song", [f"AAAA asset line {i:02d} AAAA\r\n" for i in range(24)]

        * = $0200
start:  push    "ROM:song", 0
        call    RIA_OP_OPEN, O_RDONLY
        sta     fd
        cmp     #$FF
        bne     opened
        say     "ASSET OPEN FAILED e="
        jsr     show_errno
        stp
opened: say     "probe A reading ROM:song\r\n"

next:   push    SEEK_SET, 0, 0, 0, 0
        call_on fd, RIA_OP_LSEEK
        push    MARK, 0
        call_on fd, RIA_OP_READ_XSTACK
        cpx     #$FF
        bne     read
        say     "\r\nREAD FAILED e="
        jsr     show_errno
        jmp     next
read:   cmp     #MARK
        beq     whole
        call    RIA_OP_DROP_XSTACK
        say     "\r\nSHORT HEAD\r\n"
        jmp     next

whole:  lda     RIA_XSTACK
        sta     letter
        call    RIA_OP_DROP_XSTACK
        lda     letter
        cmp     last
        beq     rest
        sta     last
        say     "\r\n*** ASSET NOW READS "
        lda     letter
        jsr     putc
        say     " (built A) ***\r\n"

rest:   push    CHUNK, 0
        call_on fd, RIA_OP_READ_XSTACK
        cpx     #$FF
        beq     tick
        tax
        beq     tick            ; the end of the asset
:       lda     RIA_XSTACK
        dex
        bne     :-
        bra     rest

tick:   inc     passes
        jne     next
        lda     #'.'
        jsr     putc
        inc     passes+1
        lda     passes+1
        and     #$0F
        jne     next
        say     "\r\n"
        lda     letter
        jsr     putc
        say     " ok\r\n"
        jmp     next

show_errno:
        lda     RIA_ERRNO
        jsr     puthex
        say     "\r\n"
        rts

fd:     .res 1
letter: .res 1                  ; what this pass read
last:   .byte 'A'
passes: .res 2
