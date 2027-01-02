; Makes each file call once on SAVE:, the only drive of the FPGA machines, the
; Pocket and the MiSTer. The rules of the file calls are filetest's to test, on
; the emulator. This is for what only the fabric and the host's file path can
; fail: each call goes from the 6502 through the firmware to the card. One file
; has 8 KB, which the MiSTer reads as many blocks through the SD buffer, and
; the Pocket as many chunks through pocket_file's window.
;
; The first call, a MKDIR, is the first write to SAVE:, which makes the .sav.
; On a Pocket card without the /Saves folder that fails, and the first failure
; prints this line, with the frames that the call took:
;
;       STORAGE save.refused errno=<n> frames=<n>
;
; The program tries again until the test puts the folder on the card, 255
; times at most. Then each test prints PASS or FAIL, and the last line is
;
;       STORAGE DONE pass=<n> fail=<n> skip=0
;
; What it made is removed at the end, which cuts the .sav back.

.include "rp6asm.inc"

PREFIX  = "STORAGE"                     ; what each line begins with
.include "expect.inc"

READ_ONLY   = 1                 ; an attribute of a file

; The file: HEAD bytes from XSTACK, BIG from XRAM, and then GAP that a seek past
; the end makes, which are zeros. BIG is two of SAVE:'s clusters.
HEAD    = 256
BIG     = $2000
GAP     = 200
SIZE    = HEAD + BIG + GAP
ASSET   = 300

def payload(count):
    """Bytes for a file. No 128 of them are like another 128, so a read that
    returns the wrong part of the file shows."""
    return [(13 + 7 * i + 37 * (i // 128)) % 256 for i in range(count)]

.xram
sent:   .byte   payload(HEAD + BIG)
.segment BACK
back:   .res    BIG
.end

.asset "payload", payload(ASSET)


.segment TESTS
head:   .byte   payload(HEAD)           ; how the file begins, in RAM
zeros:  .byte   [0] * GAP

.segment ZEROPAGE
fd:     .res    uint8
des:    .res    uint8
tries:  .res    uint8
frames: .res    uint8

.segment BUFFERS
got:    .res    HEAD
entry:  .res    f_stat_t

.segment CODE
reset:  ria_attr_set #2, #RIA_ATTR_ERRNO_OPT
        jsr     log_start
        jsr     tests_begin

        test    "mkdir.first"
        stz     tries
        lda     RIA_VSYNC
        sta     frames
@again: f_mkdir "DIR"
        bpl     @made
        lda     tries
        bne     :+                      ; only the first failure has a line
        lda     RIA_VSYNC
        sec
        sbc     frames
        sta     frames
        jsr     line_begin
        line    "save.refused errno="
        lda     RIA_ERRNO
        jsr     line_byte
        line    " frames="
        lda     frames
        jsr     line_byte
        jsr     line_end
:       inc     tries
        jne     @again
        f_mkdir "DIR"
@made:  expect

        test    "chdir"
        chdir   "DIR"
        expect

        test    "getcwd"
        getcwd
        expect  low=1, high=255

        test    "open"
        open_file "BIG.DAT", #O_RDWR | O_CREAT | O_TRUNC
        expect  low=3, high=15
        sta     fd

        test    "write.xstack"
        xstack_push head, #HEAD
        write_xstack fd
        expect  value=HEAD

        test    "write.xram"
        write_xram #sent + HEAD, #BIG, fd
        expect  value=BIG

        test    "lseek.gap"
        f_lseek #SIZE, #SEEK_SET, fd
        expect  value=SIZE

        test    "syncfs"
        syncfs  fd
        expect

        test    "lseek.start"
        f_lseek #0, #SEEK_SET, fd
        expect  value=0

        test    "read.xstack"
        read_xstack #HEAD, fd
        expect  value=HEAD
        xstack_pop got
        expect_same got, head, HEAD

        test    "read.xram"
        read_xram #back, #BIG, fd
        expect  value=BIG
        expect_same_xram back, sent + HEAD, BIG

        test    "read.gap"
        read_xstack #GAP, fd
        expect  value=GAP
        xstack_pop got
        expect_same got, zeros, GAP

        test    "read.eof"
        read_xstack #16, fd
        expect  value=0

        test    "close"
        close_file fd
        expect

        test    "stat"
        f_stat  "BIG.DAT"
        expect
        xstack_pop entry, #size(f_stat_t)
        expect  at=entry.fsize, value=SIZE

        test    "chmod.set"
        f_chmod "BIG.DAT", #READ_ONLY, #READ_ONLY
        expect

        test    "chmod.clear"
        f_chmod "BIG.DAT", #0, #READ_ONLY
        expect

; 2020-01-02 03:04:06, made 2019-05-06 07:08:10
DATE        = 2020 - 1980 << 9 | 1 << 5 | 2
TIME        = 3 << 11 | 4 << 5 | 6 // 2
MADE_DATE   = 2019 - 1980 << 9 | 5 << 5 | 6
MADE_TIME   = 7 << 11 | 8 << 5 | 10 // 2

        test    "utime"
        f_utime "BIG.DAT", #DATE, #TIME, #MADE_DATE, #MADE_TIME
        expect

        test    "rename"
        rename  "BIG.DAT", "BIG2.DAT"
        expect

        test    "opendir"
        f_opendir "."
        expect  low=0, high=7
        sta     des

        test    "readdir"
        f_readdir des
        expect

        test    "telldir"
        f_telldir des
        expect  value=1

        test    "seekdir"
        f_seekdir #0, des
        expect

        test    "rewinddir"
        f_rewinddir des
        expect

        test    "closedir"
        f_closedir des
        expect

        test    "getfree"
        f_getfree "SAVE:"
        expect
        xstack_pop got, #8
        expect  at=got, low=1, high=$FFFFFFFF

        test    "setlabel"
        f_setlabel "SAVE:STORAGE"
        expect

        test    "getlabel"
        f_getlabel "SAVE:"
        expect  value=len("STORAGE")

; The asset comes from the ROM as the host staged it.
        test    "rom.open"
        open_file "ROM:payload", #O_RDONLY
        expect  low=3, high=15
        sta     fd

        test    "rom.read"
        read_xram #back, #ASSET, fd
        expect  value=ASSET
        expect_same_xram back, sent, ASSET

        test    "rom.close"
        close_file fd
        expect

        test    "exec"                  ; these machines have none
        ria_exec
        expect  fails=ENOSYS

        test    "remove.file"
        remove  "BIG2.DAT"
        expect

        test    "chdir.up"
        chdir   ".."
        expect

        test    "remove.dir"
        remove  "DIR"
        expect

        end_test
        jsr     tests_done
        ria_exit #0
