; Asks the time over and over, so that the firmware has a ROM running while
; the OSD changes (mister.osd_settings_reach_the_firmware).

.include "test.inc"

start:  say     "asking the time\n"
again:  time
        xstack_drop                     ; the time, which nothing reads
        bra     again
