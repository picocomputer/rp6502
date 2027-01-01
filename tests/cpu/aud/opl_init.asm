; Clears the page of the OPL2 and plays a note, then writes more than the
; queue of 256 holds.

.include "sound.inc"

        .xram
        .segment OPL, at=$F000, type=bss
opl:    .bss    256
        .end

        .org $0300
; The page has 135 registers. The queue holds them and the eleven writes of
; the note.
reset:  xreg    0, 1, 1, opl
        store   RIA_ADDR0, <(opl+1)
        store   RIA_ADDR0+1, >opl
        lda     #0
        ldx     #$FF
clear:  sta     RIA_RW0
        dex
        bne     clear
        opl_note

; 2,040 writes of zero to register 1 overflow the queue, and change nothing
; that a machine without a queue plays. The step of zero stays on the register.
        store   RIA_STEP0, 0
        store   RIA_ADDR0, <(opl+1)
        store   RIA_ADDR0+1, >opl
        lda     #0
        ldy     #8
burst:  ldx     #$FF
:       sta     RIA_RW0
        dex
        bne     :-
        dey
        bne     burst
        store   RIA_STEP0, 1
        halt

def opl_drops(path):
    """The OPL2's drop count from a savestate. A software machine decides each
    write as the 6502 makes it and keeps the count in the AUD_ chunk, whose
    id, version and length come before its fields: two resamplers of 201
    bytes and the 8-byte samples made come before it."""
    with open(path, "rb") as f:
        blob = f.read()
    at = blob.index(b"AUD_") + 10 + 2 * 201 + 8
    return int.from_bytes(blob[at:at + 4], "big")

def test_opl_init(emu):
    peaks = record(emu, 3).peaks()
    emu('state save "init.sst"')
    # The clear and the note fit the queue, so the note sounds, loud from its
    # first frame.
    assert next(filter(None, peaks), 0) > LOUD, f"no loud note in frames 0-2: {peaks}"
    # The writes after them that do not fit are counted.
    assert 0 < opl_drops("init.sst") <= 2040
