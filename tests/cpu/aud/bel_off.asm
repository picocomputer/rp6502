; Turns the bell off and writes a BEL, then turns it back on and writes
; another.

.include "sound.inc"

        .org $0200
go:     .res 1                  ; the script sets it

        .org $0300
reset:  ria_attr_set #0, #RIA_ATTR_BEL
        store   RIA_TX, '\a'
wait:   lda     go
        beq     wait
        ria_attr_set #1, #RIA_ATTR_BEL
        store   RIA_TX, '\a'
        halt

def test_bel_off(emu):
    emu(r'wait "\a" within 10')
    assert not max(record(emu, 16).peaks()), "a BEL rang with the bell off"
    emu(r"""
        uint8(go) = 1
        wait "\a" within 10
        """)
    # No silence reaches 32.
    assert max(record(emu, 4).peaks()) > 32, "no bell once it was back on"
