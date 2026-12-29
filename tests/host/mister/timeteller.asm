; Asks the time over and over, so that the firmware has a ROM running while
; the OSD changes (mister.osd_settings_reach_the_firmware).

.include "test.inc"

start:  say     "asking the time\n"
again:  call    RIA_OP_TIME_GET
        call    RIA_OP_DROP_XSTACK      ; the time, which nothing reads
        bra     again
