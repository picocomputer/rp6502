; Reads the program's clock over and over, for test_psleep, which compares the
; readings before a sleep and after it.

.include "test.inc"

start:  ria_attr_get #RIA_ATTR_CLK_RUN_MS
        bra     start
