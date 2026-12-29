; Closes stdout, and opens the console again. Exits with the number of calls
; that returned something other than they should.

.include "test.inc"

.macro check want                       ; A is what the call returned
        cmp     #want
        beq     @good
        inc     wrong
@good:
.end

start:  call    RIA_OP_CLOSE, 1
        check   0
        push    "lost\n"
        call    RIA_OP_WRITE_XSTACK, 1
        check   $FF                     ; closed
        call    RIA_OP_CLOSE, 3
        check   $FF                     ; never open
        call    RIA_OP_CLOSE, 4
        check   $FF
        push    "CON:1"
        call    RIA_OP_OPEN, O_RDWR
        check   1                       ; the lowest free descriptor
        push    "ok\n"
        call    RIA_OP_WRITE_XSTACK, 1

        lda     wrong
        sta     RIA_A
        stz     RIA_X
        call    RIA_OP_EXIT

wrong:  .byte 0

def test_close_console(emu):
    emu(r"""
        wait exit
        expect exit 0
        expect-not "lost"
        expect "ok\n"
        """)
