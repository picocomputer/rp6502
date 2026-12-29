; Reads 0 bytes from stdin, and keeps what the read returned. A read that
; waited for a line would never get to done.

.include "test.inc"

        * = $0200
done:   .res 1
ret:    .res 2

        * = $0300
start:  stz     RIA_XSTACK
        stz     RIA_XSTACK
        call    RIA_OP_READ_XSTACK, 0
        sta     ret
        stx     ret+1
        store   done, 1
        halt

def test_zeroread(emu):
    emu("""
        wait done 1 10
        peek ret 0 0

        # Nothing is reading stdin now, so nothing echoes a typed key.
        type "q"
        run 2
        expect-not console "q"
        """)
