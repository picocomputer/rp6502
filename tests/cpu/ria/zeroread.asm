; Reads 0 bytes from stdin, and keeps what the read returned. A read that
; waited for a line would never get to done.

.include "test.inc"

        .org $0200
done:   .uint8 0
ret:    .int16 0

        .org $0300
reset:  read_xstack #0, #0
        sta     ret
        stx     ret+1
        store   done, 1
        halt

def test_zeroread(emu):
    emu("""
        wait uint8(done) == 1 within 10
        expect uint16(ret) == 0

        # Nothing is reading stdin now, so nothing echoes a typed key.
        input "q"
        run 2
        expect "q" not in .console
        """)
