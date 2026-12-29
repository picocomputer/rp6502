; Echoes what is typed, read from TTY:, up to a period.

.include "test.inc"

start:  push    "TTY:"
        call    RIA_OP_OPEN, O_RDONLY
        sta     fd

poll:   push    word(8)                 ; up to 8 bytes
        call_on fd, RIA_OP_READ_XSTACK
        tax
        beq     poll
echo:   lda     RIA_XSTACK
        jsr     putc
        cmp     #'.'
        beq     done
        dex
        bne     echo
        bra     poll

done:   call_on fd, RIA_OP_CLOSE
        stp

fd:     .res 1

def test_tty_keys(emu):
    emu(r"""
        run 10
        key a+ctrl
        wait "\x01"
        type "\2"
        wait "\x02"
        type "\x41\102"
        wait "AB"
        type "\r\n"
        wait "\r\n"
        key space
        wait " "
        key minus
        wait "-"
        key 3+shift
        wait "#"
        key kp5
        wait "\x1B[E"
        lock num on
        key kp5
        wait "5"
        key kp5+shift
        wait "\x1B[E"
        key a+shift
        wait "A"
        lock caps on
        key a
        wait "A"
        key a+shift
        wait "a"
        key 3
        wait "3"
        key a+ctrl
        wait "\x01"
        lock caps off
        key a
        wait "a"
        key 2+ctrl
        key 2+shift+ctrl
        key space+ctrl
        key 3+ctrl
        key 4+ctrl
        key 5+ctrl
        key 6+ctrl
        key 7+ctrl
        key 8+ctrl
        key slash+ctrl
        wait "\0\0\0\x1B\x1C\x1D\x1E\x1F\x7F\x1F"
        type "console reads."
        wait "console reads."
        """)
