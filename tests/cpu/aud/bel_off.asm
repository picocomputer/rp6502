; Turns the bell off and writes a BEL, then turns it back on and writes
; another.

.include "sound.inc"

        * = $0200
go:     .res 1                  ; the script sets it

        * = $0300
start:  push    0
        call    RIA_OP_ATTR_SET, RIA_ATTR_BEL
        store   RIA_TX, '\a'
wait:   lda     go
        beq     wait
        push    1
        call    RIA_OP_ATTR_SET, RIA_ATTR_BEL
        store   RIA_TX, '\a'
        halt

from sound import *

def test_bel_off(emu):
    emu("""
        wait "\\a" 10
        wav "off.wav" 16
        poke go 1
        wait "\\a" 10
        wav "on.wav" 4
        """)
    assert not max(peaks(mono("off.wav"))), "a BEL rang with the bell off"
    p = peaks(mono("on.wav"))
    # No silence reaches 32.
    assert max(p) > 32, f"no bell once it was back on: peaks {p}"
