; Prints what xreg(), and the calls that read and set attributes, return: A and
; X, and then the two bytes of errno. test_xreg.cpp and test_xregs.cpp check it
; against xreg_console.h.

.include "test.inc"

; Prints the result of the call that ended.
show:   jsr     putc
        txa
        jsr     putc
show_errno:
        lda     RIA_ERRNO
        jsr     putc
        lda     RIA_ERRNO+1
        jmp     putc

.macro get attribute
        call    RIA_OP_ATTR_GET, attribute
        jsr     show
.end

.macro set attribute, value
        push    word(value), 0, 0
        call    RIA_OP_ATTR_SET, attribute
        jsr     show
.end

.macro set_xreg device, channel, index, *values
        xreg    device, channel, index, *values
        jsr     show
.end

; The four bytes of a random number, to an address.
.macro draw address
        call    RIA_OP_ATTR_GET, RIA_ATTR_LRAND
        sta     address
        stx     address+1
        lda     RIA_SREG
        sta     address+2
        lda     RIA_SREG+1
        sta     address+3
.end

; ATTR_ERRNO_OPT is set first. Every errno is -1 until a program selects an
; errno map, so without it every failed call below would print the same errno.
start:  set     RIA_ATTR_ERRNO_OPT, 1   ; cc65

; These reads come before any call that fails. RIA_ERRNO is zero when a program
; starts and a successful call leaves it unchanged, so this is the only point
; where zero shows that none of the four reads failed. Only the errno is
; printed, because the value a read returns depends on the machine. The Pocket
; firmware reads the run clock from the MTIME counter, and the emulator
; computes it from the scanline count.
.for attribute in (RIA_ATTR_CLK_RUN_MS, RIA_ATTR_CLK_RUN_CS, RIA_ATTR_CLK_RUN_DS, RIA_ATTR_CLK_RUN_S)
        call    RIA_OP_ATTR_GET, attribute
        jsr     show_errno
.end

; EINVAL is 7, the BEL character, and errno keeps it after the first call that
; sets it, so nearly every result below prints a BEL. The bell is muted before
; them.
        get     RIA_ATTR_BEL
        set     RIA_ATTR_BEL, 0
        get     RIA_ATTR_BEL

; Channel 15 of the VGA is its control channel, which a program may not write:
; EACCES. The rest here fail with EINVAL.
        set_xreg 1, 15, 0, 0
        set_xreg 8, 0, 0, 0  ; no such device
        set_xreg 7, 0, 0, 0  ; the bus's idle message, which no program sends
        push    $AA, word(0), 0, 0, 1   ; a byte too many misaligns the xstack
        call    RIA_OP_XREG
        jsr     show

; A program starts on the console canvas, which is not programmable. Modes 1
; to 5 are refused there by vga_prog_fill and vga_prog_sprite. Mode 0 is the
; one that would otherwise slip through vga_prog_exclusive, which is what
; builds the console itself.
        set_xreg 1, 0, 1, 0, 0

        set_xreg 1, 0, 0, 1  ; the 320x240 canvas
; Mode 3 with 1 bpp and its config at $1000, on plane 0 over the whole canvas.
        set_xreg 1, 0, 1, 3, 0, $1000, 0, 0, 0
; Mode 4 with 3 plain sprites at $2000, on plane 1. It has no attribute 2, so
; the second one fails with EINVAL.
        set_xreg 1, 0, 1, 4, 0, $2000, 3, 1, 0, 0
        set_xreg 1, 0, 1, 4, 2, $2000, 3, 1, 0, 0
; Mode 5 with 2 sprites of 16x16 in 4 bpp at $3000, on plane 2.
        set_xreg 1, 0, 1, 5, 10, $3000, 2, 2, 0, 0
; Mode 0 puts the console on a plane of a graphics canvas, which is allowed, so
; the refusal above is the console canvas and not mode 0. Plane 1 holds sprites
; here and no fill, so this disturbs nothing that test_xregs.cpp reads.
        set_xreg 1, 0, 1, 0, 1

; The keyboard is at index 0 and the mouse at 1, so two values set both. The
; index goes up with each value, so two at 3 reach 4, which the channel does
; not have.
        set_xreg 0, 0, 0, $1000, $1100
        set_xreg 0, 0, 3, $1200, $1300

; The values may go up to index $FF and no further. The call fails with EINVAL
; before it writes any, rather than wrap to the canvas and the mode.
        set_xreg 2, 0, $FF, 0, 0
        set_xreg 1, 1, $FE, 0, 0
        set_xreg 1, 0, $FF, 0, 1, 3

; The PSG's 64 bytes may start anywhere they fit in XRAM: at an odd address and
; across a page, but not past the end ($FFC2).
.for address in ($9000, $9001, $FFC2, $90C2, $8000)
        set_xreg 0, 1, 0, address
.end
; So may the 256 bytes of the OPL: off a page ($F001), but not past the end
; ($FF01).
.for address in ($FF01, $F001, $F000)
        set_xreg 0, 1, 1, address
.end

; There is no code page 1252, so that set fails with EINVAL and 850 stays.
.for page in (850, 1252, 437)
        set     RIA_ATTR_CODE_PAGE, page
        get     RIA_ATTR_CODE_PAGE
.end

        get     RIA_ATTR_EXIT_CODE
        get     RIA_ATTR_SIGINT

; 9000 is above PHI2_MAX_KHZ, so that set fails with EINVAL and 1000 stays. The
; last set puts back the rate the program started at.
        get     RIA_ATTR_PHI2_KHZ
        set     RIA_ATTR_PHI2_KHZ, 1000
        get     RIA_ATTR_PHI2_KHZ
        set     RIA_ATTR_PHI2_KHZ, 9000
        get     RIA_ATTR_PHI2_KHZ
        set     RIA_ATTR_PHI2_KHZ, 8000

; Two random numbers are compared, and only whether they differ is printed,
; because the emulator and the Pocket firmware seed the generator with
; different values. The generator has full period and its output function is a
; bijection, so two consecutive draws always differ before the 31-bit mask, and
; match after it only when bit 31 is their sole difference.
        draw    first
        jsr     show_errno
        draw    second
        ldx     #3
compare:
        lda     first,x
        cmp     second,x
        bne     differ
        dex
        bpl     compare
        lda     #0
        bra     compared
differ: lda     #1
compared:
        jsr     putc
        set     RIA_ATTR_LRAND, 0

        get     RIA_ATTR_RLN_LENGTH
        set     RIA_ATTR_RLN_LENGTH, 0
        get     RIA_ATTR_RLN_LENGTH
        set     RIA_ATTR_RLN_LENGTH, 256
        set     RIA_ATTR_RLN_LENGTH, 254

; The struct tm of 2025-01-01 12:00:00 UTC, a Wednesday. tim_gmtime is the same
; C on every machine, but on the Pocket it is built for the RV32.
TIME = 1735732800
        push    word(TIME & $FFFF), word(TIME >> 16)
        call    RIA_OP_GMTIME
        ldx     #18
pull:   lda     RIA_XSTACK
        jsr     putc
        dex
        bne     pull

; DROP_XSTACK needs no spin, so the bytes pushed right after it land on an
; empty xstack, and the call sees only them.
        push    $CC, $BB, $AA
        store   RIA_OP, RIA_OP_DROP_XSTACK
        set_xreg 0, 0, 0, $1000

; ATTR_BEL takes no 2, and the bell stays muted. The attribute acts at once and
; the console prints at its line's pace, so the BELs already sent have a frame
; to go out before the bell is unmuted. Then the last byte is the one BEL that
; rings.
        set     RIA_ATTR_BEL, 2
        ldx     #2
frame:  lda     RIA_VSYNC
:       cmp     RIA_VSYNC
        beq     :-
        dex
        bne     frame
        push    1, 0, 0, 0
        call    RIA_OP_ATTR_SET, RIA_ATTR_BEL
        call    RIA_OP_ATTR_GET, RIA_ATTR_BEL
        jsr     putc
        lda     #$07
        jsr     putc
        stp

first:  .res 4
second: .res 4
