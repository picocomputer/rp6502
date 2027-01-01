; The speed of write_xram and read_xram, with every sound engine playing. For
; each size of a block it writes TPUT_TOTAL bytes to TPUT_FILE, reads them
; back, and prints a row: the block size, the KB/s of the writes and of the
; reads, and their milliseconds. The time of the writes is from after the open
; to after the close. That of the reads is only the calls of read_xram, and
; after each one PCM gets 4 KB of silence. A failed call prints a line that
; starts with "?", and ends the program.
;
; With -D AUDIO=0 no sound plays, which is the speed of the drive alone.

.include "test.inc"
.include "sounds.inc"
from texts import TPUT_FILE, TPUT_SIZES

.weak
AUDIO = 1
.end

TPUT_TOTAL = 512 * 1024

        .xram
        .segment BUFFER, at=$0000, type=bss
buffer: .bss    max(TPUT_SIZES)
        .segment SILENCE, at=$8000, type=bss
silence: .bss   4096
silence_end:
        .segment PSG, at=$FE00, type=bss
psg:    .bss    64
        .segment OPL, at=$FF00, type=bss
opl:    .bss    256
        .end

.segment ZEROPAGE, at=$00, type=bss
fd:         .bss 1
pcm:        .bss 1
block:      .bss 2              ; the bytes in a block
blocks:     .bss 2              ; how many make TPUT_TOTAL
left:       .bss 2              ; how many are still to do
result:     .bss 2              ; what a call returned
now:        .bss 4              ; milliseconds, as are the next three
began:      .bss 4
write_ms:   .bss 4
read_ms:    .bss 4
number:     .bss 4
divisor:    .bss 4
rest:       .bss 4
trial:      .bss 4
width:      .bss 1              ; the columns for a number

; Little-endian numbers of several bytes.
.macro copy target, source, count=4
.for i in range(count)
        lda     source+i
        sta     target+i
.end
.end

.macro clear target, count=4
.for i in range(count)
        stz     target+i
.end
.end

.macro add target, source       ; target = target + source
        clc
.for i in range(4)
        lda     target+i
        adc     source+i
        sta     target+i
.end
.end

.macro subtract target, source  ; target = target - source
        sec
.for i in range(4)
        lda     target+i
        sbc     source+i
        sta     target+i
.end
.end

; After a call: ends the program if it failed.
.macro expect_success call
        bpl     right
        jsr     failed
        say     call
        jmp     failed_why
right:
.end

; After a call: ends the program if it did not transfer a whole block.
.macro expect_block call
        cmp     block
        bne     wrong
        cpx     block+1
        beq     right
wrong:  jsr     failed
        say     call
        jmp     failed_why
right:
.end

; A variable of count bytes to the console: show block, 2, columns=5
.macro show source, count, columns=0
        copy    number, source, count
        clear   number+count, 4-count
        store   width, columns
        jsr     print_number
.end

.segment CODE
reset:  ria_attr_set #2, #RIA_ATTR_ERRNO_OPT
.if AUDIO
        jsr     clear_silence
        jsr     sounds_start
        expect_success "open PCM:48000,16,2"
        sta     pcm
.end
        say     f"{TPUT_FILE}, {TPUT_TOTAL // 1024} KB per block size, "
.if AUDIO
        say     "PSG, OPL2, and PCM playing\r\n"
.else
        say     "no audio\r\n"
.end
        say     "block   write KB/s  read KB/s\r\n"
.for count in TPUT_SIZES
        store   block, <count
        store   block+1, >count
        store   blocks, <(TPUT_TOTAL // count)
        store   blocks+1, >(TPUT_TOTAL // count)
        jsr     measure
.end
        remove  path
        say     "done\r\n"
        ria_exit #0

path:   .byte   TPUT_FILE, 0

; Writes and reads the file in blocks of one size, and prints the row.
measure:
        open_file path, #O_WRONLY | O_CREAT | O_TRUNC
        expect_success f"open {TPUT_FILE}"
        sta     fd
        jsr     clock
        copy    began, now
        copy    left, blocks, 2
@write: write_xram #buffer, block, fd
        expect_block "write_xram"
        jsr     count_block
        bne     @write
        close_file fd
        expect_success "close"
        jsr     clock
        copy    write_ms, now
        subtract write_ms, began

        open_file path, #O_RDONLY
        expect_success f"open {TPUT_FILE}"
        sta     fd
        clear   read_ms
        copy    left, blocks, 2
@read:  jsr     clock
        copy    began, now
        read_xram #buffer, block, fd
        sta     result
        stx     result+1
        jsr     clock
        add     read_ms, now
        subtract read_ms, began
        lda     result
        ldx     result+1
        expect_block "read_xram"
.if AUDIO
        write_xram #silence, #size(silence, silence_end), pcm
.end
        jsr     count_block
        jne     @read
        close_file fd
        expect_success "close"

        show    block, 2, columns=5
        say     "   "
        copy    divisor, write_ms
        jsr     print_speed
        say     " "
        copy    divisor, read_ms
        jsr     print_speed
        say     "   ("
        show    write_ms, 4
        say     " ms, "
        show    read_ms, 4
        say     " ms)\r\n"
        rts

; One block less is left. Z set: that was the last.
count_block:
        lda     left
        bne     :+
        dec     left+1
:       dec     left
        lda     left
        ora     left+1
        rts

; The time since the 6502 started, to now.
clock:  ria_attr_get #RIA_ATTR_CLK_RUN_MS
        sta     now
        stx     now+1
        copy    now+2, RIA_SREG, 2
        rts

.optional
clear_silence:
        store   RIA_STEP0, 1
        store   RIA_ADDR0, <silence
        store   RIA_ADDR0+1, >silence
        ldy     #>size(silence, silence_end)
        ldx     #0
:       stz     RIA_RW0
        inx
        bne     :-
        dey
        bne     :-
        rts
.end

; Begins the line of a call that failed. A and X are what it returned.
failed: sta     result
        stx     result+1
        lda     #'?'
        jmp     putc

; Ends that line, after the name of the call, and the program: " failed: " and
; the errno if the call returned -1, or else how much of the block it did.
failed_why:
        lda     result
        and     result+1
        cmp     #$FF
        beq     @errno
        say     " returned "
        show    result, 2
        say     " of "
        show    block, 2
        jmp     @end

@errno: say     " failed: "
        ldy     #0
@next:  lda     errnos,y
        beq     @number         ; it has no name here
        iny
        cmp     RIA_ERRNO
        beq     @name
:       iny                     ; past the name
        lda     errnos-1,y
        bne     :-
        bra     @next
@name:  lda     errnos,y
        beq     @end
        jsr     putc
        iny
        bra     @name

@number: say    "errno "
        show    RIA_ERRNO, 2
@end:   say     "\r\n"
        ria_exit #1

; Each errno: its number, its name and a 0. Another 0 ends the table.
ERRNO_NAMES = ("ENOENT", "ENOMEM", "EACCES", "ENODEV", "EMFILE", "EBUSY",
               "EINVAL", "ENOSPC", "EEXIST", "EAGAIN", "EIO", "EINTR",
               "ENOSYS", "ESPIPE", "ERANGE", "EBADF", "ENOEXEC", "EUNKNOWN")
errnos:
.for name in ERRNO_NAMES
        .byte   {name}, name, 0
.end
        .byte   0
errnos_end:
.assert size(errnos, errnos_end) <= 256, "Y does not reach all of the table"

; The KB/s of TPUT_TOTAL bytes in the milliseconds in divisor, in 10 columns.
; It is 0 for no time at all.
print_speed:
        store   width, 10
        lda     divisor
        ora     divisor+1
        ora     divisor+2
        ora     divisor+3
        beq     @none
.for i in range(4)
        store   number+i, (TPUT_TOTAL // 1024 * 1000) >> 8 * i & $FF
.end
        jsr     divide
        bra     print_number
@none:  clear   number

; number in decimal, at the right of width columns. The digits come out last
; one first, so they go on the stack, and Y counts them.
print_number:
        clear   divisor
        store   divisor, 10
        ldy     #0
@digit: jsr     divide
        lda     rest
        ora     #'0'
        pha
        iny
        lda     number
        ora     number+1
        ora     number+2
        ora     number+3
        bne     @digit
@pad:   cpy     width
        bcs     @print
        lda     #' '
        jsr     putc
        dec     width
        bra     @pad
@print: pla
        jsr     putc
        dey
        bne     @print
        rts

; number = number / divisor, and what remains is in rest. Y is kept.
divide: clear   rest
        ldx     #32
@bit:   asl     number
        rol     number+1
        rol     number+2
        rol     number+3
        rol     rest
        rol     rest+1
        rol     rest+2
        rol     rest+3
        copy    trial, rest
        subtract trial, divisor
        bcc     @next           ; the divisor does not fit
        copy    rest, trial
        inc     number
@next:  dex
        bne     @bit
        rts
