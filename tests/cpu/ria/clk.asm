; The calls about time, and the code page, which strftime writes its text in.
; What they return stays in RAM.

.include "test.inc"
import os
import time as clock

SET_TIME = 1735732800           ; 2025-01-01 12:00:00 UTC

; A 16-bit result, in A and X, to an address.
.macro keep address
        sta     address
        stx     address+1
.end

        .org $0200
reset:  ria_attr_set #2, #RIA_ATTR_ERRNO_OPT
        ria_attr_get #RIA_ATTR_CODE_PAGE
        keep    page

        xstack_push july, #size(tm)
        strftime "café %z".encode("cp437")
        keep    length
        say     "["
        write_xstack #1         ; the text it left on XSTACK
        say     "]"

        time_set #SET_TIME
        keep    refused
        lda     RIA_ERRNO
        ldx     RIA_ERRNO+1
        keep    errno

        time
        keep    got
        xstack_pop now, #8

        gmtime  #SET_TIME
        xstack_pop utc, #size(tm)
        localtime #SET_TIME
        xstack_pop local, #size(tm)

        ria_attr_set #850, #RIA_ATTR_CODE_PAGE
        ria_attr_get #RIA_ATTR_CODE_PAGE
        keep    new_page
        ria_exit #0

july:       int16  0, 0, 12, 1, 6, 125, 2, 181, 0    ; 2025-07-01 12:00:00, a Tuesday

page:       uint16  0
length:     uint16  0
refused:    int16  0
errno:      uint16  0
got:        int16  0
now:        int64  0            ; seconds
utc:        .byte [0] * size(tm)
local:      .byte [0] * size(tm)
new_page:   uint16  0

def test_clk(rom):
    os.environ["TZ"] = "PST8"
    with rp6502.Emu("--cp", "437", rom) as emu:
        # The emulator's clock can be a few milliseconds behind Python's, so
        # a second is allowed here.
        before = int(clock.time()) - 1
        emu("""
            wait "[café -0800]"
            wait status.exit == 0
            expect uint16(page) == 437
            # Ten bytes in the code page. Counted in UTF-8 it would be 11.
            expect uint16(length) == 10
            # Setting the time is refused, because the clock is the host's.
            expect int16(refused) == -1
            expect uint16(errno) == EACCES
            expect uint16(got) == 0
            # 12:00 UTC is 04:00 in PST8.
            expect uint8(utc+tm.tm_hour) == 12
            expect uint8(local+tm.tm_hour) == 4
            expect uint16(new_page) == 850
            """)
        after = int(clock.time())
        now = emu("int64(now)")
        assert before <= now <= after, \
            f"time_get read {now}, not between {before} and {after}"
        emu("""
            # The code page that the program set is gone when it runs again.
            uint16(page) = 0
            start
            wait status.exit == 0
            expect uint16(page) == 437
            """)
