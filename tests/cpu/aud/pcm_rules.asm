; The rules of the PCM device as a program sees them. It keeps what each call
; returns, for the test here and for test_aud.cpp.

.include "sound.inc"

        .segment SAMPLES, at=$1000, in=XRAM
samples: uint8 * 8192           ; whatever is there: nobody listens

        .org $00
fd:     uint8(0)

        .org $0200
answers:
open_48001:     int16(0)        ; 48001 Hz is refused
errno_48001:    uint16(0)
open_48000:     int16(0)
open_busy:      int16(0)        ; so is a second open
errno_busy:     uint16(0)
room:           int16(0)        ; SEEK_END: the size of the buffer
write_8192:     int16(0)        ; takes the 4096 that fit
left:           int16([0] * 3)  ; SEEK_CUR, three times as they play
sync:           int16(0)        ; waits until they have
left_synced:    int16(0)
write_4096:     int16(0)
emptied:        int16(0)        ; SEEK_SET empties the buffer
left_set:       int16(0)
closed:         int16(0)
reopen:         int16(0)
write_800:      int16(0)        ; 100 ms at 8000 Hz, which the close waits out
vsync_before:   uint8(0)
vsync_after:    uint8(0)
close_800:      int16(0)
write_exit:     int16(0)        ; half a second, which the exit does not
done:           uint8(0)

; A and X, what a call returned, to a word: keep sync
.macro keep value
        sta     value
        stx     value+1
.end

.macro keep_errno value
        lda     RIA_ERRNO
        ldx     RIA_ERRNO+1
        keep    value
.end

        .org $0300
reset:  ria_attr_set #2, #RIA_ATTR_ERRNO_OPT
        open_file "PCM:48001,16,2", #O_WRONLY
        keep    open_48001
        keep_errno errno_48001
        open_file "PCM:48000,16,2", #O_WRONLY
        keep    open_48000
        sta     fd
        open_file "PCM:8000,8,1", #O_WRONLY
        keep    open_busy
        keep_errno errno_busy

        f_lseek #0, #SEEK_END, fd
        keep    room
        write_xram #samples, #8192, fd
        keep    write_8192
        f_lseek #0, #SEEK_CUR, fd
        keep    left
.for i in (1, 2)
        ldy     #25             ; 32,150 cycles, 771 bytes at 8 MHz
        jsr     delay
        f_lseek #0, #SEEK_CUR, fd
        keep    left+2*i
.end
        syncfs  fd
        keep    sync
        f_lseek #0, #SEEK_CUR, fd
        keep    left_synced
        write_xram #samples, #4096, fd
        keep    write_4096
        f_lseek #0, #SEEK_SET, fd
        keep    emptied
        f_lseek #0, #SEEK_CUR, fd
        keep    left_set
        close_file fd
        keep    closed

        open_file "PCM:8000,8,1", #O_WRONLY
        keep    reopen
        sta     fd
        write_xram #samples, #800, fd
        keep    write_800
        lda     RIA_VSYNC
        sta     vsync_before
        close_file fd
        keep    close_800
        lda     RIA_VSYNC
        sta     vsync_after

        open_file "PCM:8000,8,1", #O_WRONLY
        sta     fd
        write_xram #samples, #4096, fd
        keep    write_exit
        store   done, 1
        ria_exit #0

def test_pcm_rules(emu):
    emu("""
        wait val(done) == 1 within 60
        expect val(open_48001) == -1
        expect val(errno_48001) == EINVAL
        expect val(open_48000) >= 0
        expect val(open_busy) == -1
        expect val(errno_busy) == EBUSY
        expect val(room) == 4096
        expect val(write_8192) == 4096
        """)

    # Whole stereo samples of 16 bits, 771 bytes less each time.
    left = emu("val(left)")
    assert 4096 >= left[0] > left[1] > left[2] > 0 \
        and all(n % 4 == 0 for n in left) \
        and all(abs(a - b - 771) < 771 // 8 for a, b in zip(left, left[1:])), f"SEEK_CUR {left}"

    emu("""
        expect val(sync) == 0
        expect val(left_synced) == 0
        expect val(write_4096) == 4096
        expect val(emptied) == 0
        expect val(left_set) == 0
        expect val(closed) == 0
        expect val(reopen) >= 0
        expect val(write_800) == 800
        expect val(close_800) == 0
        # The close waits out 100 ms.
        expect 5 <= (val(vsync_after) - val(vsync_before)) % 256 <= 7
        expect val(write_exit) == 4096
        wait status.exit == 0 within 2
        """)
