; Echoes what is typed, read from TTY:, up to a period.

.include "test.inc"

reset:  open_file "TTY:", #O_RDONLY
        sta     fd

poll:   read_xstack #8, fd      ; up to 8 bytes
        tax
        beq     poll
echo:   lda     RIA_XSTACK
        jsr     putc
        cmp     #'.'
        beq     done
        dex
        bne     echo
        bra     poll

done:   close_file fd
        stp

fd:     .uint8 0

def test_tty_keys(emu):
    emu(r"""
        run 10
        input a+ctrl
        wait "\x01"
        input "\2"
        wait "\x02"
        input "\x41\102"
        wait "AB"
        input "\r\n"
        wait "\r\n"
        input space
        wait " "
        input minus
        wait "-"
        input 3+shift
        wait "#"
        input kp5
        wait "\x1B[E"
        .keyboard.num = 1
        input kp5
        wait "5"
        input kp5+shift
        wait "\x1B[E"
        input a+shift
        wait "A"
        .keyboard.caps = 1
        input a
        wait "A"
        input a+shift
        wait "a"
        input 3
        wait "3"
        input a+ctrl
        wait "\x01"
        .keyboard.caps = 0
        input a
        wait "a"
        input 2+ctrl 2+shift+ctrl space+ctrl 3+ctrl 4+ctrl 5+ctrl 6+ctrl 7+ctrl 8+ctrl slash+ctrl
        wait "\0\0\0\x1B\x1C\x1D\x1E\x1F\x7F\x1F"
        input "console reads."
        wait "console reads."
        """)
