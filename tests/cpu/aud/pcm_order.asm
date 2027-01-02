; Writes to the PCM device from XRAM and then from XSTACK, from every
; alignment and leaving every remainder. At one byte a second the buffer still
; holds them all when test_aud.cpp looks. Byte i of the stream is i * 7 + 3.

.include "sound.inc"

FROM_XRAM = [1, 3, 2, 5, 7, 4, 9, 6, 11, 13, 8, 1, 1, 1, 17, 30, 2, 3]
FROM_XSTACK = [1, 2, 3, 5, 7, 4, 6, 1, 3]

def stream(at, count):
    return [(i * 7 + 3) & 0xFF for i in range(at, at + count)]

        .xram
        .org $1000
bytes_xram: .byte stream(0, sum(FROM_XRAM))
        .end

        .org $00
fd:     uint8  0

        .org $0200
counts: int16 [0] * len(FROM_XRAM + FROM_XSTACK)    ; what each write returns
done:   uint8  0

        .org $0300
reset:  open_file "PCM:1,8,1", #O_WRONLY
        sta     fd
.for i, count in enumerate(FROM_XRAM)
        write_xram #bytes_xram+sum(FROM_XRAM[:i]), #count, fd
        sta     counts+2*i
        stx     counts+2*i+1
.end
.for i, count in enumerate(FROM_XSTACK)
        xstack_push bytes(stream(sum(FROM_XRAM + FROM_XSTACK[:i]), count))
        write_xstack fd
        sta     counts+2*(len(FROM_XRAM)+i)
        stx     counts+2*(len(FROM_XRAM)+i)+1
.end
        store   done, 1
        halt
