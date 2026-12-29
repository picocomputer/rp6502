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
; times at most. Then each check prints PASS or FAIL, and the last line is
;
;       STORAGE DONE pass=<n> fail=<n>
;
; What it made is removed at the end, which cuts the .sav back.

.include "test.inc"

LSEEK_LLVM  = $1D               ; RIA_OP_LSEEK, with 0 for the start of the file
ERRNO_LLVM  = 2                 ; the errno numbers of llvm-mos
ENOSYS      = 38                ; one of them
READ_ONLY   = 1                 ; an attribute of a file
STDOUT      = 1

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
        * = $4000
back:   .bss    BIG
        .end

.asset "payload", payload(ASSET)


; ---- Checks

        * = $00
got:    .res 4                  ; the result of the call
errno:  .res 1
differs: .res 1                 ; not 0: the data that was read is wrong
inline: .res 2                  ; what follows the jsr of a check
passed: .res 1
failed: .res 1
seen:   .res 1
length: .res 1                  ; of the line
fd:     .res 1
dir:    .res 1
tries:  .res 1
frames: .res 1

; Checks what the call before it returned in A and X, a value from low to high:
; check "open", 3, 15
.macro check name, low, high=low
        jsr     judge
        .dword  low, high
        .byte   name, 0
.end

; The same for a call that returns four bytes
.macro check32 name, low, high=low
        jsr     judge32
        .dword  low, high
        .byte   name, 0
.end

; Compares bytes from a port with those sent. A and X keep what the call
; before it returned.
.macro same port, data, count
        pha
        phx
        store   RIA_STEP1, 1
        store   RIA_ADDR1, <data
        store   RIA_ADDR1+1, >data
        ldx     #<count
        ldy     #>(count+255)
@loop:  lda     port
        cmp     RIA_RW1
        beq     @next
        store   differs, 1
@next:  dex
        bne     @loop
        dey
        bne     @loop
        plx
        pla
.end

; Text to stdout, which gets it at the end of the line
.macro print text
        ldx     #0
@next:  lda     @text,x
        beq     @end
        jsr     out
        inx
        bra     @next
@text:  .byte   text, 0
@end:
.end


; ---- The file calls

        * = $0200
start:  push    ERRNO_LLVM, 0
        call    RIA_OP_ATTR_SET, RIA_ATTR_ERRNO_OPT

        lda     RIA_VSYNC
        sta     frames
first:  push    "DIR", 0
        call    RIA_OP_MKDIR
        cpx     #$FF
        bne     made
        lda     tries
        bne     again
        lda     RIA_ERRNO
        sta     errno
        lda     RIA_VSYNC
        sec
        sbc     frames
        sta     frames
        print   "STORAGE save.refused errno="
        lda     errno
        jsr     decimal
        print   " frames="
        lda     frames
        jsr     decimal
        print   "\n"
again:  inc     tries
        jne     first
        lda     #$FF            ; the last one failed too
        tax
made:   check   "mkdir.first", 0

        push    "DIR", 0
        call    RIA_OP_CHDIR
        check   "chdir", 0
        call    RIA_OP_GETCWD
        check   "getcwd", 1, 255

        push    "BIG.DAT", 0
        call    RIA_OP_OPEN, O_RDWR | O_CREAT | O_TRUNC
        sta     fd
        check   "open", 3, 15

        store   RIA_STEP0, -1   ; the last byte is pushed first
        store   RIA_ADDR0, <(sent+HEAD-1)
        store   RIA_ADDR0+1, >(sent+HEAD-1)
        ldx     #<HEAD
:       lda     RIA_RW0
        sta     RIA_XSTACK
        dex
        bne     :-
        call_on fd, RIA_OP_WRITE_XSTACK
        check   "write.xstack", HEAD
        push    <BIG, >BIG, <(sent+HEAD), >(sent+HEAD)
        call_on fd, RIA_OP_WRITE_XRAM
        check   "write.xram", BIG
        push    0, <SIZE, >SIZE, 0, 0
        call_on fd, LSEEK_LLVM
        check32 "lseek.gap", SIZE
        call_on fd, RIA_OP_SYNCFS
        check   "syncfs", 0

        push    SEEK_SET, 0, 0, 0, 0
        call_on fd, RIA_OP_LSEEK
        check32 "lseek.start", 0
        push    <HEAD, >HEAD
        call_on fd, RIA_OP_READ_XSTACK
        same    RIA_XSTACK, sent, HEAD
        check   "read.xstack", HEAD
        push    <BIG, >BIG, <back, >back
        call_on fd, RIA_OP_READ_XRAM
        jsr     from_back
        same    RIA_RW0, sent+HEAD, BIG
        check   "read.xram", BIG
        push    GAP, 0
        call_on fd, RIA_OP_READ_XSTACK
        pha
        ldy     #GAP
zeros:  lda     RIA_XSTACK
        beq     :+
        sta     differs
:       dey
        bne     zeros
        pla
        check   "read.gap", GAP
        push    16, 0
        call_on fd, RIA_OP_READ_XSTACK
        check   "read.eof", 0
        call_on fd, RIA_OP_CLOSE
        check   "close", 0

        push    "BIG.DAT", 0
        call    RIA_OP_STAT
        jsr     pull32
        check32 "stat", SIZE
        push    READ_ONLY, "BIG.DAT", 0
        call    RIA_OP_CHMOD, READ_ONLY
        check   "chmod.set", 0
        push    0, "BIG.DAT", 0
        call    RIA_OP_CHMOD, READ_ONLY
        check   "chmod.clear", 0

; 2020-01-02 03:04:06, made 2019-05-06 07:08:10
DATE        = 2020 - 1980 << 9 | 1 << 5 | 2
TIME        = 3 << 11 | 4 << 5 | 6 // 2
MADE_DATE   = 2019 - 1980 << 9 | 5 << 5 | 6
MADE_TIME   = 7 << 11 | 8 << 5 | 10 // 2
        push    <MADE_DATE, >MADE_DATE, <TIME, >TIME, <DATE, >DATE, "BIG.DAT", 0
        store   RIA_X, >MADE_TIME
        call    RIA_OP_UTIME, <MADE_TIME
        check   "utime", 0
        push    "BIG2.DAT", 0, "BIG.DAT", 0
        call    RIA_OP_RENAME
        check   "rename", 0

        push    ".", 0
        call    RIA_OP_OPENDIR
        sta     dir
        check   "opendir", 0, 7
        call_on dir, RIA_OP_READDIR
        check   "readdir", 0
        call_on dir, RIA_OP_TELLDIR
        check32 "telldir", 1
        push    0, 0, 0, 0
        call_on dir, RIA_OP_SEEKDIR
        check   "seekdir", 0
        call_on dir, RIA_OP_REWINDDIR
        check   "rewinddir", 0
        call_on dir, RIA_OP_CLOSEDIR
        check   "closedir", 0

        push    "SAVE:", 0
        call    RIA_OP_GETFREE
        jsr     pull32          ; how much is free, before the total
        check32 "getfree", 1, $FFFFFFFE ; $FFFFFFFF is a failure
        push    "SAVE:STORAGE", 0
        call    RIA_OP_SETLABEL
        check   "setlabel", 0
        push    "SAVE:", 0
        call    RIA_OP_GETLABEL
        check   "getlabel", 7

; The asset comes from the ROM as the host staged it.
        push    "ROM:payload", 0
        call    RIA_OP_OPEN, O_RDONLY
        sta     fd
        check   "rom.open", 3, 15
        push    <ASSET, >ASSET, <back, >back
        call_on fd, RIA_OP_READ_XRAM
        jsr     from_back
        same    RIA_RW0, sent, ASSET
        check   "rom.read", ASSET
        call_on fd, RIA_OP_CLOSE
        check   "rom.close", 0

; These machines have no EXEC. The program goes on.
        call    RIA_OP_EXEC
        check   "exec", $FFFFFFFF
        lda     errno
        ldx     #0
        check   "exec.errno", ENOSYS

        push    "BIG2.DAT", 0
        call    RIA_OP_REMOVE
        check   "remove.file", 0
        push    "..", 0
        call    RIA_OP_CHDIR
        check   "chdir.up", 0
        push    "DIR", 0
        call    RIA_OP_REMOVE
        check   "remove.dir", 0

        print   "STORAGE DONE pass="
        lda     passed
        jsr     decimal
        print   " fail="
        lda     failed
        jsr     decimal
        print   "\n"
        exit    0


; ---- Subroutines

; Points RIA_RW0 at back. A and X are kept.
from_back:
        pha
        store   RIA_STEP0, 1
        store   RIA_ADDR0, <back
        store   RIA_ADDR0+1, >back
        pla
        rts

; The four bytes that a call left on XSTACK become what it returned, unless it
; failed.
pull32: cpx     #$FF
        beq     @failed
        lda     RIA_XSTACK
        ldx     RIA_XSTACK
        ldy     RIA_XSTACK
        sty     RIA_SREG
        ldy     RIA_XSTACK
        sty     RIA_SREG+1
        rts
@failed: stx    RIA_SREG
        stx     RIA_SREG+1
        rts

; Prints the line of a check and counts it. The limits and the name follow the
; jsr. This also empties XSTACK.
judge32:
        ldy     RIA_SREG
        sty     got+2
        ldy     RIA_SREG+1
        bra     judge_all
judge:  ldy     #0
        cpx     #$FF            ; -1 in two bytes is -1 in four
        bne     :+
        dey
:       sty     got+2
judge_all:
        sty     got+3
        sta     got
        stx     got+1
        lda     RIA_ERRNO
        sta     errno
        pla
        sta     inline
        pla
        sta     inline+1

        print   "STORAGE "
        ldy     #9
@name:  lda     (inline),y
        beq     @back
        jsr     out
        iny
        bra     @name
@back:  tya                     ; return to what follows the name
        clc
        adc     inline
        tax
        lda     inline+1
        adc     #0
        pha
        phx

        lda     differs
        bne     @fail
        sec                     ; got - low
.for i in range(4)
        ldy     #1+i
        lda     got+i
        sbc     (inline),y
.end
        bcc     @fail
        sec                     ; high - got
.for i in range(4)
        ldy     #5+i
        lda     (inline),y
        sbc     got+i
.end
        bcc     @fail
        inc     passed
        print   " PASS\n"
        rts

@fail:  inc     failed
        print   " FAIL got=$"
.for i in (3, 2, 1, 0)
        lda     got+i
        jsr     hex
.end
        print   " errno="
        lda     errno
        jsr     decimal
        lda     differs
        beq     :+
        stz     differs
        print   ", and the data differs"
:       print   "\n"
        rts

; A to stdout, as two hex digits. X and Y are kept.
hex:    pha
        lsr
        lsr
        lsr
        lsr
        jsr     @digit
        pla
        and     #$0F
@digit: ora     #'0'
        cmp     #'9'+1
        bcc     out
        adc     #'A'-'9'-2      ; (C=1)
        bra     out

; A to stdout, as a decimal number. X is lost.
decimal:
        stz     seen
.for power in (100, 10)
        ldx     #0
@count: cmp     #power
        bcc     @counted
        sbc     #power
        inx
        bra     @count
@counted: pha
        txa
        ora     seen            ; no zeros before the number
        beq     @none
        store   seen, '0'
        txa
        ora     #'0'
        jsr     out
@none:  pla
.end
        ora     #'0'

; A to stdout, which gets a line at a time. X and Y are kept.
out:    phx
        ldx     length
        sta     line,x
        inc     length
        cmp     #'\n'
        bne     @done
        call    RIA_OP_DROP_XSTACK
        ldx     length
        stz     length
@push:  dex
        lda     line,x
        sta     RIA_XSTACK
        txa
        bne     @push
        call    RIA_OP_WRITE_XSTACK, STDOUT
@done:  plx
        rts

line:   .res 80
