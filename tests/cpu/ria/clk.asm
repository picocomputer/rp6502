; The calls about time, and the code page, which strftime writes its text in.
; What they return stays in RAM.

.include "test.inc"
import os, struct, time

EACCES   = 13                   ; in the errno numbers of llvm-mos
SET_TIME = 1735732800           ; 2025-01-01 12:00:00 UTC

; A 16-bit result, in A and X, to an address.
.macro keep address
        sta     address
        stx     address+1
.end

; The hour that a call makes of SET_TIME.
.macro hour_of op, address
        push    set_time
        call    op
        ldx     #5              ; tm_sec, tm_min and the low byte of tm_hour
@next:  lda     RIA_XSTACK
        dex
        bne     @next
        sta     address
        call    RIA_OP_DROP_XSTACK
.end

set_time = struct.pack("<q", SET_TIME)

        * = $0200
start:  push    word(2), word(0)        ; the errno numbers of llvm-mos
        call    RIA_OP_ATTR_SET, RIA_ATTR_ERRNO_OPT
        call    RIA_OP_ATTR_GET, RIA_ATTR_CODE_PAGE
        keep    page

; 2025-07-01 12:00:00, a Tuesday, as the nine words of a struct tm, after the
; format.
        push    "café %z".encode("cp437"), 0, struct.pack("<9h", 0, 0, 12, 1, 6, 125, 2, 181, 0)
        call    RIA_OP_STRFTIME
        keep    length
        say     "["
        call    RIA_OP_WRITE_XSTACK, 1  ; the text it left on XSTACK
        say     "]"

        push    set_time
        call    RIA_OP_TIME_SET
        keep    refused
        lda     RIA_ERRNO
        ldx     RIA_ERRNO+1
        keep    errno

        call    RIA_OP_TIME_GET
        keep    got
        ldx     #0
copy:   lda     RIA_XSTACK
        sta     now,x
        inx
        cpx     #8
        bne     copy

        hour_of RIA_OP_GMTIME, utc_hour
        hour_of RIA_OP_LOCALTIME, local_hour

        push    word(850), word(0)
        call    RIA_OP_ATTR_SET, RIA_ATTR_CODE_PAGE
        call    RIA_OP_ATTR_GET, RIA_ATTR_CODE_PAGE
        keep    new_page
        exit    0

page:       .res 2
length:     .res 2
refused:    .res 2
errno:      .res 2
got:        .res 2
now:        .res 8              ; seconds
utc_hour:   .res 1
local_hour: .res 1
new_page:   .res 2

def test_clk(rom):
    os.environ["TZ"] = "PST8"
    with rp6502.Emu("--cp", "437", rom) as emu:
        # The emulator's clock can be a few milliseconds behind Python's, so
        # a second is allowed here.
        before = int(time.time()) - 1
        emu("""
            wait "[café -0800]"
            wait exit
            expect exit 0
            peek page 437&$FF 437>>8
            # Ten bytes in the code page. Counted in UTF-8 it would be 11.
            peek length 10 0
            # Setting the time is refused, because the clock is the host's.
            peek refused $FF $FF
            peek errno EACCES 0
            peek got 0 0
            # 12:00 UTC is 04:00 in PST8.
            peek utc_hour 12
            peek local_hour 4
            peek new_page 850&$FF 850>>8
            """)
        after = int(time.time())
        now = int.from_bytes(emu["now", 8], "little", signed=True)
        assert before <= now <= after, \
            f"time_get read {now}, not between {before} and {after}"
        emu("""
            # The code page that the program set is gone when it runs again.
            poke page 0 0
            sys run
            wait exit
            expect exit 0
            peek page 437&$FF 437>>8
            """)
