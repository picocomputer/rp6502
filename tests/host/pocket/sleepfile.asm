; Writes a file on SAVE:, its working directory, then reads it over and over
; and prints a count after each read, so console output that is lost across a
; sleep shows as a gap in the count after the wake. Each count is five bytes,
; so the 16 bytes that the RIA's TX queue holds (core/ria/regs.sv) are of at
; most four counts.
;
; CODE_PAGE=850 makes sleepcp of it. It sets that code page first, and the name
; of its file has a byte that is another character in 437, the page that the
; machine starts in, so a wake must read the name in 850 again to reopen the
; file. It also reads its ROM's asset, by turns with the file, so a wake must
; reopen both where they were. Its file is shorter, so the reads after a wake
; still get to the end and start over.

.include "test.inc"

.weak
CODE_PAGE = 0
.end

UNIT    = "0123456789ABCDEF"    ; each read starts at the 0
CHUNK   = len(UNIT)

.if CODE_PAGE
NAME    = "ø.dat".encode(f"cp{CODE_PAGE}")      ; the cent sign in 437
WHERE   = f"in {CODE_PAGE}"
UNITS   = 16
.asset "unit"
        .byte   UNIT * 4
.end
.else
NAME    = "probe.dat"
WHERE   = NAME
UNITS   = 64
.end

        .org $0200
reset:
.if CODE_PAGE
        ria_attr_set #CODE_PAGE, #RIA_ATTR_CODE_PAGE
.end
        open_file NAME, #O_WRONLY | O_CREAT | O_TRUNC
        jsr     opened
        sta     fd
write:  xstack_push UNIT
        write_xstack fd
        cpx     #$FF
        bne     :+
        say     "\r\nFILE WRITE FAILED e="
        jsr     show_errno
        stp
:       dec     left
        bne     write
        close_file fd

        open_file NAME, #O_RDONLY
        jsr     opened
        sta     fd
.if CODE_PAGE
        open_file "ROM:unit", #O_RDONLY
        jsr     opened
        sta     other
.end
        say     f"counting, reading {WHERE}\r\n"

loop:   read_xstack #CHUNK, fd
        cpx     #$FF
        bne     read
        say     "\r\nREAD FAILED e="
        jsr     show_errno
        jmp     loop
read:   tax
        bne     some
        f_lseek #0, #SEEK_SET, fd
        jmp     loop

; The rest is read too, because the next call fails when bytes are left under
; what it is given.
some:   lda     RIA_XSTACK
        sta     head
@next:  dex
        beq     @whole
        lda     RIA_XSTACK
        bra     @next
@whole: lda     head
        cmp     #'0'
        beq     count
        say     "\r\nCHUNK CROOKED head="
        lda     head
        jsr     puthex
        say     "\r\n"

count:  inc     counter
        bne     :+
        inc     counter+1
:       lda     counter+1
        jsr     puthex
        lda     counter
        jsr     puthex
        lda     #' '
        jsr     putc
.if CODE_PAGE
        lda     fd              ; the other file is next
        ldx     other
        sta     other
        stx     fd
.end
        jmp     loop

; Stops the program when an open failed. A is kept.
opened: cmp     #$FF
        beq     :+
        rts
:       say     "\r\nFILE OPEN FAILED e="
        jsr     show_errno
        stp

show_errno:
        lda     RIA_ERRNO
        jsr     puthex
        say     "\r\n"
        rts

fd:     uint8(0)                ; the file that is read next
.if CODE_PAGE
other:  uint8(0)
.end
left:   uint8(UNITS)            ; to write
head:   .byte 0                 ; the first byte of a read
counter: uint16(0)
