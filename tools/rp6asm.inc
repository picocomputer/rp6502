; The Picocomputer 6502: its registers, and what the operating system does.
;
;         .include "rp6asm.inc"
;
; To include it in several files of a program is fine: it goes in once.
; The manual describes all of it: https://picocomputer.github.io

.once


; ---- The RIA

RIA_READY   = $FFE0             ; the console: bit 7 set, TX takes a byte; bit 6 set, RX has one
RIA_TX      = $FFE1             ; write a byte to the console
RIA_RX      = $FFE2             ; read a byte from the console
RIA_VSYNC   = $FFE3             ; goes up by 1 every 1/60 second

RIA_RW0     = $FFE4             ; the byte of XRAM at ADDR0
RIA_STEP0   = $FFE5             ; added to ADDR0 after each use of RW0, -128 to 127
RIA_ADDR0   = $FFE6             ; 2 bytes
RIA_RW1     = $FFE8             ; the same again, to use two places in XRAM at once
RIA_STEP1   = $FFE9
RIA_ADDR1   = $FFEA             ; 2 bytes

RIA_XSTACK  = $FFEC             ; write to push a byte, read to pull one
RIA_ERRNO   = $FFED             ; 2 bytes: why the last call failed
RIA_OP      = $FFEF             ; write one of RIA_OP_ below to start a call
RIA_IRQ     = $FFF0             ; write to turn interrupts on, read to see which came
RIA_SPIN    = $FFF1             ; jsr here to wait for the call; the result is in A and X
RIA_BUSY    = $FFF2             ; bit 7 set: the call still runs
RIA_A       = $FFF4             ; what a call gets and returns, low byte
RIA_X       = $FFF6             ; high byte
RIA_SREG    = $FFF8             ; bytes 3 and 4 of a 4-byte value; A and X hold bytes 1 and 2

; The bits of RIA_IRQ
RIA_IRQ_VSYNC   = $80
RIA_IRQ_SIGINT  = $40           ; Ctrl-C
RIA_IRQ_OP      = $20           ; a call has finished


; ---- Calls, for RIA_OP

; The program
RIA_OP_EXIT             = $FF
RIA_OP_ARGV             = $08
RIA_OP_EXEC             = $09
RIA_OP_ATTR_GET         = $0A   ; the attributes are below
RIA_OP_ATTR_SET         = $0B
RIA_OP_DROP_XSTACK      = $00   ; empties XSTACK
RIA_OP_XREG             = $01   ; see xreg below

; Files
RIA_OP_OPEN             = $14
RIA_OP_CLOSE            = $15
RIA_OP_READ_XSTACK      = $16   ; to XSTACK
RIA_OP_READ_XRAM        = $17   ; to XRAM
RIA_OP_WRITE_XSTACK     = $18
RIA_OP_WRITE_XRAM       = $19
RIA_OP_LSEEK            = $1A   ; whence is 0 for the current position, 1 for the end, 2 for the start
RIA_OP_SYNCFS           = $1E
RIA_OP_ISATTY           = $11
RIA_OP_DUP              = $12
RIA_OP_DUP2             = $13

; Files by name
RIA_OP_STAT             = $1F
RIA_OP_REMOVE           = $1B
RIA_OP_RENAME           = $1C
RIA_OP_CHMOD            = $26
RIA_OP_UTIME            = $27

; Directories and drives
RIA_OP_OPENDIR          = $20
RIA_OP_READDIR          = $21
RIA_OP_CLOSEDIR         = $22
RIA_OP_TELLDIR          = $23
RIA_OP_SEEKDIR          = $24
RIA_OP_REWINDDIR        = $25
RIA_OP_MKDIR            = $28
RIA_OP_CHDIR            = $29
RIA_OP_GETCWD           = $2B
RIA_OP_SETLABEL         = $2C
RIA_OP_GETLABEL         = $2D
RIA_OP_GETFREE          = $2E

; The line editor
RIA_OP_RLN_LASTKEY      = $30
RIA_OP_RLN_PEEK         = $31
RIA_OP_RLN_POKE         = $32

; Time
RIA_OP_GMTIME           = $3A
RIA_OP_LOCALTIME        = $3B
RIA_OP_MKTIME           = $3C
RIA_OP_STRFTIME         = $3D
RIA_OP_TIME_SET         = $3E
RIA_OP_TIME_GET         = $3F


; ---- Attributes, for RIA_OP_ATTR_GET and RIA_OP_ATTR_SET

RIA_ATTR_ERRNO_OPT          = $00   ; which numbers RIA_ERRNO uses; set this first
RIA_ATTR_PHI2_KHZ           = $01   ; the speed of the 6502
RIA_ATTR_CODE_PAGE          = $02
RIA_ATTR_RLN_LENGTH         = $03   ; the most characters in a line that is typed
RIA_ATTR_LRAND              = $04   ; a random number
RIA_ATTR_BEL                = $05   ; 0 silences the bell
RIA_ATTR_LAUNCHER           = $06   ; 1 makes this program the launcher
RIA_ATTR_EXIT_CODE          = $07   ; of the last program that ended
RIA_ATTR_SIGINT             = $08   ; 1 after Ctrl-C
RIA_ATTR_RLN_CAPS           = $09   ; 1 makes typed letters capitals, 2 swaps them
RIA_ATTR_RLN_WIDTH          = $0A   ; columns of the terminal
RIA_ATTR_RLN_HEIGHT         = $0B   ; rows of the terminal
RIA_ATTR_RLN_SUPPRESS_NL    = $0C   ; 1 leaves the cursor on the line after Enter
RIA_ATTR_TERM_QUIET         = $0D   ; 1 stops the replies of the VGA terminal
RIA_ATTR_PCM_UNDERRUNS      = $0E
RIA_ATTR_OPL_OVERRUNS       = $0F
RIA_ATTR_CLK_RUN_MS         = $10   ; the time since the 6502 started, in 1/1000 second
RIA_ATTR_CLK_RUN_CS         = $11   ; in 1/100 second
RIA_ATTR_CLK_RUN_DS         = $12   ; in 1/10 second
RIA_ATTR_CLK_RUN_S          = $13   ; in seconds


; ---- The vectors of the 6502

; Each holds the address of a routine:
;
;         * = IRQ_VECTOR
;         .word   handler

NMI_VECTOR      = $FFFA
RESET_VECTOR    = $FFFC         ; where the program begins, if not at the label start
IRQ_VECTOR      = $FFFE         ; for brk too


; ---- The 6522 VIA

VIA         = $FFD0
VIA_PB      = VIA+$0            ; port B
VIA_PA1     = VIA+$1            ; port A
VIA_DDRB    = VIA+$2            ; the direction of each pin of port B, 1 is out
VIA_DDRA    = VIA+$3            ; and of port A
VIA_T1CL    = VIA+$4            ; timer 1, low byte
VIA_T1CH    = VIA+$5            ; high byte
VIA_T1LL    = VIA+$6            ; its latch, low byte
VIA_T1LH    = VIA+$7            ; high byte
VIA_T2CL    = VIA+$8            ; timer 2, low byte
VIA_T2CH    = VIA+$9            ; high byte
VIA_SR      = VIA+$A            ; the shift register
VIA_CR      = VIA+$B            ; auxiliary control
VIA_PCR     = VIA+$C            ; peripheral control
VIA_IFR     = VIA+$D            ; which interrupts came
VIA_IER     = VIA+$E            ; which interrupts are on
VIA_PA2     = VIA+$F            ; port A without the handshake


; ---- Extended registers

; Sets extended registers: the one at index, and with more values those after
; it. This maps the keyboard to its place in XRAM:
;
;         .xram
; keyboard: .bss  32
;         .end
;         xreg    0, 0, 0, keyboard
;
; A and X return 0, or -1 if a value was refused. Y is kept.
;
; Each value is pushed on XSTACK, high byte first. That is done byte by byte,
; or by a loop where that is shorter.

.macro xreg device, channel, index, *values

def is_zero(byte):              # a name defined further down is not known yet
    return isinstance(byte, int) and byte == 0

.macro push byte
.if is_zero(byte)
        stz     RIA_XSTACK
.else
        lda     #byte
        sta     RIA_XSTACK
.end
.end

.for value in values
.assert not isinstance(value, int) or -$8000 <= value <= $FFFF, f"{value} does not fit in two bytes, which hold -32768 to 65535"
.end

count = 3 + 2 * len(values)
zeros = sum([is_zero(byte) for byte in [device, channel, index]
             + [byte for v in values if isinstance(v, int) for byte in (>v, <v)]])

; Byte by byte, each takes 5 bytes of code, or 3 if it is zero. The loop takes
; 13, and 1 for each byte in its table.
.if 5 * count - 2 * zeros <= 13 + count
        push    device
        push    channel
        push    index
.for value in values
        push    >value
        push    <value
.end
.else
        ldx     #count
@next:  lda     table-1,x       ; from the end of the table to its start
        sta     RIA_XSTACK
        dex
        bne     @next
        bra     call
table:
.for value in reversed(values)
        .byte   <value, >value
.end
        .byte   index, channel, device
.end
call:   lda     #RIA_OP_XREG
        sta     RIA_OP
        jsr     RIA_SPIN
.end
