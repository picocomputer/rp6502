; Closes stdout, and opens the console again. Exits with the number of calls
; that returned something other than they should.

.include "test.inc"

.macro check want                       ; A is what the call returned
        cmp     #want
        beq     @good
        inc     wrong
@good:
.end

reset:  close_file #1
        check   0
        xstack_push "lost\n"
        write_xstack #1
        check   $FF                     ; closed
        close_file #3
        check   $FF                     ; never open
        close_file #4
        check   $FF
        open_file "CON:1", #O_RDWR
        check   1                       ; the lowest free descriptor
        xstack_push "ok\n"
        write_xstack #1

        ria_exit uint8(wrong)

wrong:  .byte 0

def test_close_console(emu):
    emu(r"""
        wait .status.exit == 0
        expect "lost" not in .stdout
        expect "ok\n"
        """)
