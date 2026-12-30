; The rules of the PCM device as a program sees them. It keeps what each call
; returns, for the test here and for test_aud.cpp.

.include "sound.inc"

        .xram
        * = $1000
samples: .bss   8192            ; whatever is there: nobody listens
        .end

        * = $00
fd:     .res 1

        * = $0200
answers:
open_48001:     .res 2          ; 48001 Hz is refused
errno_48001:    .res 2
open_48000:     .res 2
open_busy:      .res 2          ; so is a second open
errno_busy:     .res 2
room:           .res 2          ; SEEK_END: the size of the buffer
write_8192:     .res 2          ; takes the 4096 that fit
left:           .res 6          ; SEEK_CUR, three times as they play
sync:           .res 2          ; waits until they have
left_synced:    .res 2
write_4096:     .res 2
emptied:        .res 2          ; SEEK_SET empties the buffer
left_set:       .res 2
closed:         .res 2
reopen:         .res 2
write_800:      .res 2          ; 100 ms at 8000 Hz, which the close waits out
vsync_before:   .res 1
vsync_after:    .res 1
close_800:      .res 2
write_exit:     .res 2          ; half a second, which the exit does not
done:           .res 1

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

        * = $0300
start:  ria_attr_set #2, #RIA_ATTR_ERRNO_OPT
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
    emu("wait done 1 60")
    result = lambda name: int.from_bytes(emu[name, 2], "little")

    def check(**want):
        for name, value in want.items():
            assert result(name) == value, f"{name} is {result(name)}, not {value}"

    check(open_48001=0xFFFF, errno_48001=EINVAL)
    assert result("open_48000") < 0x8000, f"open 48000: {result('open_48000'):04X}"
    check(open_busy=0xFFFF, errno_busy=EBUSY)
    check(room=4096, write_8192=4096)

    # Whole stereo samples of 16 bits, 771 bytes less each time.
    left = [result(f"left+{i}") for i in (0, 2, 4)]
    assert 4096 >= left[0] > left[1] > left[2] > 0 \
        and all(n % 4 == 0 for n in left) \
        and all(abs(a - b - 771) < 771 // 8 for a, b in zip(left, left[1:])), f"SEEK_CUR {left}"

    check(sync=0, left_synced=0)
    check(write_4096=4096, emptied=0, left_set=0)
    check(closed=0)
    assert result("reopen") < 0x8000, f"open again: {result('reopen'):04X}"
    check(write_800=800, close_800=0)
    frames = (emu["vsync_after"] - emu["vsync_before"]) & 0xFF
    assert 5 <= frames <= 7, f"the close of 100 ms took {frames} frames"
    check(write_exit=4096)
    emu("""
        wait exit 2
        expect exit 0
        """)
