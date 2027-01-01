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

RIA_XSTACK  = $FFEC             ; write to push a byte, read to pop one
RIA_ERRNO   = $FFED             ; 2 bytes: why the last call failed, one of the E names below
RIA_OP      = $FFEF             ; write the number of an operation to start it, as f_lseek.op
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


; ---- Attributes, for ria_attr_get and ria_attr_set

RIA_ATTR_ERRNO_OPT          = $00   ; the numbers in RIA_ERRNO: 2 for those below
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
;         .segment VECTORS, at=IRQ_VECTOR
;         .word   handler

NMI_VECTOR      = $FFFA
RESET_VECTOR    = $FFFC         ; where the program begins: the label reset fills it in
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

def ria_is_list(value):         # the arrays of NumPy too
    return isinstance(value, (list, tuple, range)) or hasattr(type(value), "tolist")

; The values, with what is in each list in its place.
def ria_flat(values):
    flat = []
    for value in values:
        value = value.tolist() if hasattr(type(value), "tolist") else value
        flat += ria_flat(value) if ria_is_list(value) else [value]
    return flat


; Sets extended registers: the one at index, and with more values those after
; it. This maps the keyboard to its place in XRAM:
;
;         .xram
;         .segment KEYS, type=bss
; keyboard: .bss  32
;         .end
;         xreg    0, 0, 0, keyboard
;
; A and X return 0, or -1 if a value was refused. Y is kept.
;
; Each value is pushed on XSTACK, high byte first. That is done byte by byte,
; or by a loop where that is shorter.

.macro xreg device, channel, index, *values

.if any([ria_is_list(value) for value in values])
        xreg    device, channel, index, *ria_flat(values)
.else

def ria_is_zero(byte):              # a name defined further down is not known yet
    return isinstance(byte, int) and byte == 0

.macro push byte
.if ria_is_zero(byte)
        stz     RIA_XSTACK
.else
        lda     #byte
        sta     RIA_XSTACK
.end
.end

.for value in values
.assert not isinstance(value, int) or -$8000 <= value <= $FFFF, f"word must be in range(-32768, 65536), not {value}"
.end

count = 3 + 2 * len(values)
zeros = sum([ria_is_zero(byte) for byte in [device, channel, index]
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
call:   lda     #$01
        sta     RIA_OP
        jsr     RIA_SPIN
.end
.end


; ---- Operations of the RIA

; These are the API calls of the manual. Write one like an instruction, with
; its values in the order of the list below:
;
;         open_file "scores.dat", #O_RDONLY
;         bmi     failed
;         sta     fd
;         read_xstack #100, fd
;         xstack_pop scores
;         close_file fd
;
; A number:
;         #100                    ; this number
;         fd                      ; the variable at fd
;         uint8(count)            ; a variable of another size than in the list
;         a                       ; what is in A, for the last value
;         ax                      ; what is in A and X, for the last value
;
; A string, of up to 255 characters:
;         "scores.dat"            ; this text
;         name                    ; the text at name, which ends with a 0
;         (pointer)               ; the text that pointer has the address of
;
; ria_exec takes a path, and the arguments for that ROM after it:
;         ria_exec "basic.rp6502", "-d4", "trek.bas"
;
; The result is in A and X. An int32 has its upper half in RIA_SREG. bmi after
; a call branches if it failed. After an int32, look at RIA_SREG+1 for that.
;
; Where the list has pop, the call leaves data on XSTACK. Take it from there:
;         f_stat  "scores.dat"
;         xstack_pop entry, #f_stat_t.size
;
; The values of a call are written in its order. Values that are left out at
; the front are taken to be on XSTACK already, where the call before left
; them or xstack_push put them. Only what travels on XSTACK can be left out:
; "push" data, a struct, a 64-bit number, and the strings of ria_exec.
;
; Written in the call, "push" data is a text or a list, which the call puts
; on XSTACK, and a struct is the label of one. A label can't stand for "push"
; data, because how many bytes are there is not known: xstack_push takes the
; count.
;
; A call can use what the one before it left there. This prints the time:
;         time
;         localtime
;         strftime "%H:%M"
;         write_xstack #STDOUT
;
; Names such as O_RDONLY work inside their own call. Anywhere else, write
; open_file.O_RDONLY. open_file.op is the number for RIA_OP.
;
; The code and the texts that these use go in memory after your program. In a
; program with overlays, put them where they are always in memory:
;         .segment RP6ASM, after=CODE

; A size of number. int32 is one, and int32(place) says that this is what is
; in memory at place.
def ria_int(size, signed):
    def variable(place):
        return ria_variable(variable, place)

    variable.size, variable.signed = size, signed
    variable.title = f"{'int' if signed else 'uint'}{8 * size}"
    return variable


class ria_variable:
    def __init__(self, type, place):
        self.type, self.place = type, place


; Whether a number of this many bytes can be the value.
def ria_fits(value, size, signed):
    low = -(1 << 8 * size - 1) if signed else 0
    return low <= value < low + (1 << 8 * size)


RIA_ONLY_LAST = "register '{}' is not the last argument"

; Whether a value of a call is data on XSTACK, which the call can be written
; without: "push", or a struct.
def ria_pushed(param):
    return param == "push" or type(param).__name__ == "Struct"

; Makes the macro for an operation, from its ABI. The names are those of its
; values, each with its type, and of constants for them.
def ria_op(op, /, returns, pop=None, **names):
    constants = {name: value for name, value in names.items() if isinstance(value, int)}
    params = {name: value for name, value in names.items() if name not in constants}

    def macro(*args: raw):
        if not all(isinstance(arg, raw) for arg in args):
            error(f"macro '{macro.__name__}' is not callable")
            return
        if args and "strings" in params.values():
            ria_strings(args)
            args = ()
        left_out = [*params.values()][: len(params) - len(args)]    # on XSTACK already
        if len(args) > len(params) or any(not ria_pushed(p) and p not in ("strings", int64) for p in left_out):
            count = sum(not ria_pushed(p) for p in params.values())
            error(f"{macro.__name__} takes {count} argument{'s' * (count != 1)} "
                  f"but {len(args)} {'was' if len(args) == 1 else 'were'} given")
            return
        last = [*params.values()][-1] if args else None
        if args and args[-1].form in ("a", "ax") and not ria_pushed(last) and last not in ("string", int64):
            if last.size < len(args[-1].form):
                error(f"expected '{last.title}', not register 'ax'")
            asm("sta RIA_A")                # first, because the other values need A
            if last.size == 2:
                asm("stx RIA_X" if args[-1].form == "ax" else "stz RIA_X")
            args = args[:-1] + (None,)
        for (name, param), arg in zip([*params.items()][len(left_out):], args):
            if arg is None:                 # it is in its register
                continue
            if arg.form in ("a", "ax"):
                error(RIA_ONLY_LAST.format(arg.form))
            elif ria_pushed(param):
                data = arg.value
                if isinstance(data, (str, bytes)) or ria_is_list(data):
                    xstack_push(arg)
                elif param == "push":       # how many bytes are at a label is not known
                    error(f"argument '{name}' is taken from XSTACK")
                else:
                    xstack_place(arg, "xstack_from")
                    asm(f"""
                        lda #<{param.size}
                        ldx #>{param.size}
                        jsr xstack_push_bytes
                    """)
            elif param == "string":
                ria_string(arg)
            elif arg is args[-1] and param.size <= 4:
                for byte, register in zip(ria_value(arg, param), ("RIA_A", "RIA_X", "RIA_SREG", "RIA_SREG+1")):
                    ria_store(byte, register)
            else:
                short = arg is args[0] and not left_out     # the first push of the call
                for byte in reversed(ria_value(arg, param, short)):
                    ria_store(byte, "RIA_XSTACK")
        ria_store(("#", op), "RIA_OP")
        if returns:                     # ria_exit does not
            asm("jsr RIA_SPIN")

    macro.op, macro.params, macro.returns, macro.pop, macro.names = op, params, returns, pop, constants
    vars(macro).update(constants)
    return macro


; The bytes of a number, low byte first: "#" and a constant, or "" and an
; address. A short one has only as many as it needs, and the RIA fills in the
; rest.
def ria_value(arg, param, short=False):
    if arg.form == "#":
        value, size = arg.value, param.size
        if isinstance(value, int):      # the address of a label is not known yet
            if not ria_fits(value, size, param.signed):
                low = -(1 << 8 * size - 1) if param.signed else 0
                error(f"{param.title} must be in range({low}, {low + (1 << 8 * size)}), not {value}")
            while short and size > 1 and ria_fits(value, size - 1, param.signed):
                size -= 1
        return [("#", value >> 8 * i & 0xFF) for i in range(size)]

    if isinstance(arg.value, (str, bytes)) or ria_is_list(arg.value):
        error(f"expected '{param.title}', not '{type(arg.value).__name__}'")
        return [("#", 0)] * param.size
    var = arg.value if isinstance(arg.value, ria_variable) else param(arg.value)
    missing = param.size - var.type.size
    if missing < 0:
        error(f"expected '{param.title}', not '{var.type.title}'")
        return [("#", 0)] * param.size
    if missing and var.type.signed and not short:
        error(f"expected '{param.title}', not '{var.type.title}'")
    if short:                           # one 0 keeps an unsigned value positive
        missing = 1 if missing and param.signed and not var.type.signed else 0
    return [("", var.place + i) for i in range(var.type.size)] + [("#", 0)] * missing


def ria_store(byte, to):
    form, value = byte
    if form and isinstance(value, int) and value == 0:
        asm(f"stz {to}")
    else:
        asm(f"""
            lda {form}value
            sta {to}
        """)


; Pushes a path and the arguments of a ROM, the last one first, and then the
; table of where each begins.
def ria_strings(args):
    strings = []
    for arg in args:
        strings += [arg] if arg.form else [raw("", text) for text in ria_flat([arg.value])]
    if len(strings) > 16:
        error(f"too many arguments for a ROM: {len(strings) - 1}, limit 15")
        return
    for arg in reversed(strings):
        ria_string(arg, "xstack_push_arg")
    asm("jsr xstack_push_table")


; Pushes a string, with its 0.
def ria_string(arg, routine="xstack_push_string"):
    text = arg.value
    if arg.form in ("a", "ax"):
        error(RIA_ONLY_LAST.format(arg.form))
        return
    if ria_is_list(text):
        error(f"expected a string, not '{type(text).__name__}'")
        return
    if isinstance(text, (str, bytes)) and len(text) > 255:
        error(f"string is too long: {len(text)} characters, limit 255")
    if arg.form == "(":
        asm("""
            lda text
            ldx text+1
        """)
    elif isinstance(text, (str, bytes)):
        asm("""
            lda #<constant
            ldx #>constant
        .in RP6ASM
        constant: .byte text, 0
        .end
        """)
    else:
        asm("""
            lda #<text
            ldx #>text
        """)
    asm(f"jsr {routine}")


; Data to XSTACK, so that it lies there as in memory. The second value is how
; many bytes, up to 512; without it that is A and X.
;
;         xstack_push buffer, #100
;         write_xstack fd
;
; Data that is written here needs no number. It can be all that .byte takes:
;
;         xstack_push "Hello"
;         xstack_push [$CC, $BB, "Hello"]
def xstack_push(source: raw, count: raw = None):
    data = source.value
    if isinstance(data, (str, bytes)) or ria_is_list(data):
        asm("""
        .in RP6ASM
        constant: .byte data
        constant_end:
        .end
            .assert size(constant, constant_end) <= 512, "too many bytes for XSTACK: limit 512"
            ldy #<constant
            sty xstack_from
            ldy #>constant
            sty xstack_from+1
            lda #<size(constant, constant_end)
            ldx #>size(constant, constant_end)
        """)
    else:
        xstack_place(source, "xstack_from")
    xstack_count(count)
    asm("jsr xstack_push_bytes")


; Data from XSTACK to memory.
;
;         read_xstack #100, fd
;         xstack_pop buffer              ; as many bytes as it read
;         f_stat  "scores.dat"
;         xstack_pop entry, #f_stat_t.size
def xstack_pop(target: raw, count: raw = None):
    xstack_place(target, "xstack_to")
    xstack_count(count)
    asm("jsr xstack_pop_bytes")


; Empties XSTACK.
def xstack_drop():
    asm("stz RIA_OP")


; Y does it, because the count can be in A and X.
def xstack_place(arg, to):
    if arg.form in ("a", "ax"):
        error(f"expected an address, not register '{arg.form}'")
        return
    place, low, high = arg.value, "#<place", "#>place"
    if arg.form == "(":
        low, high = "place", "place+1"
    asm(f"""
        ldy {low}
        sty {to}
        ldy {high}
        sty {to}+1
    """)


def xstack_count(count):
    if count and count.form == "a":
        asm("ldx #0")
    elif count and count.form != "ax":      # and with no count it is in A and X too
        (low, first), (high, second) = ria_value(count, ria_int(2, False))
        asm(f"""
            lda {low}first
            ldx {high}second
        """)


; The string at A and X, and its 0, the last byte first. X returns its length,
; and Y is lost too.
.optional
.in RP6ASM
xstack_push_string:
        sta     @find
        stx     @find+1
        sta     @push
        stx     @push+1
        ldy     #$FF
:       iny
        lda     @find: $FFFF,y
        bne     :-
        phy
        plx
:       sta     RIA_XSTACK
        dey
        cpy     #$FF
        beq     @end
        lda     @push: $FFFF,y
        bra     :-
@end:   rts
.end
.end

; The strings of ria_exec: xstack_push_arg pushes one and keeps its length, and
; xstack_push_table pushes where each begins, counted from the start of the
; table, which ends with a 0.
.optional
.in RP6ASM
xstack_push_arg:
        jsr     xstack_push_string
        txa
        ldx     xstack_strings
        sta     xstack_lengths,x
        inc     xstack_strings
        rts

xstack_push_table:
        stz     RIA_XSTACK
        stz     RIA_XSTACK
        lda     xstack_strings  ; the size of it all: 2 bytes for each and for the 0
        asl     a
        adc     #2
        sta     xstack_offset
        stz     xstack_offset+1
        ldx     xstack_strings
@add:   sec                     ; and each string with its 0
        lda     xstack_lengths-1,x
        adc     xstack_offset
        sta     xstack_offset
        bcc     :+
        inc     xstack_offset+1
:       dex
        bne     @add
@next:  clc                     ; from the last string back to the first
        lda     xstack_offset
        sbc     xstack_lengths,x
        sta     xstack_offset
        bcs     :+
        dec     xstack_offset+1
:       lda     xstack_offset+1
        sta     RIA_XSTACK
        lda     xstack_offset
        sta     RIA_XSTACK
        inx
        cpx     xstack_strings
        bne     @next
        stz     xstack_strings
        rts

xstack_strings: .byte   0
xstack_offset:  .res    2
xstack_lengths: .res    16
.end
.end

; A and X bytes from xstack_from, the last one first.
.optional
.in RP6ASM
xstack_push_bytes:
        tay
        txa
        clc
        adc     xstack_from+1   ; the last page, of which Y has the bytes
        sta     xstack_from+1
@next:  tya
        bne     :+
        dex                     ; the page before it
        bmi     @end
        dec     xstack_from+1
:       dey
        lda     xstack_from: $FFFF,y
        sta     RIA_XSTACK
        bra     @next
@end:   rts
.end
.end

; A and X bytes to xstack_to.
.optional
.in RP6ASM
xstack_pop_bytes:
        tay
        beq     :+
        inx                     ; for the bytes that Y counts
:       txa
        beq     @end
@next:  lda     RIA_XSTACK
        sta     xstack_to: $FFFF
        inc     xstack_to
        bne     :+
        inc     xstack_to+1
:       dey
        bne     @next
        dex
        bne     @next
@end:   rts
.end
.end


int8        = ria_int(1, True)
int16       = ria_int(2, True)
int24       = ria_int(3, True)
int32       = ria_int(4, True)
int64       = ria_int(8, True)
uint8       = ria_int(1, False)
uint16      = ria_int(2, False)
uint24      = ria_int(3, False)
uint32      = ria_int(4, False)
uint64      = ria_int(8, False)

; What f_stat and f_readdir return on XSTACK
.struct f_stat_t
fsize:  .res    4
fdate:  .res    2
ftime:  .res    2
crdate: .res    2
crtime: .res    2
fattrib: .res   1
altname: .res   13
fname:  .res    256
.end

; A date and time in parts
.struct tm
tm_sec: .res    2
tm_min: .res    2
tm_hour: .res   2
tm_mday: .res   2               ; 1 to 31
tm_mon: .res    2               ; 0 to 11
tm_year: .res   2               ; years since 1900
tm_wday: .res   2               ; 0 is Sunday
tm_yday: .res   2               ; 0 to 365
tm_isdst: .res  2
.end

; The program
ria_exit        = ria_op($FF, status=int16, returns=None)
argv            = ria_op($08, returns=int16, pop="bytes")
ria_exec        = ria_op($09, argv="strings", returns=int8)
ria_attr_get    = ria_op($0A, id=uint8, returns=int32)
ria_attr_set    = ria_op($0B, val=int32, id=uint8, returns=int8)

; Files
open_file       = ria_op($14, path="string", oflag=uint8, returns=int8,
                    O_RDONLY=$01, O_WRONLY=$02, O_RDWR=$03,
                    O_CREAT=$10,        ; make the file if there is none
                    O_TRUNC=$20,        ; empty it
                    O_APPEND=$40,       ; begin at its end
                    O_EXCL=$80)         ; with O_CREAT: fail if there is one
close_file      = ria_op($15, fildes=uint8, returns=int8)
read_xstack     = ria_op($16, count=uint16, fildes=uint8, returns=int16, pop="bytes")
read_xram       = ria_op($17, xaddr=uint16, count=uint16, fildes=uint8, returns=int16)
write_xstack    = ria_op($18, buf="push", fildes=uint8, returns=int16)
write_xram      = ria_op($19, xaddr=uint16, count=uint16, fildes=uint8, returns=int16)
f_lseek         = ria_op($1D, offset=int32, whence=int8, fildes=uint8, returns=int32,
                    SEEK_SET=0, SEEK_CUR=1, SEEK_END=2)
syncfs          = ria_op($1E, fildes=uint8, returns=int8)
isatty          = ria_op($11, fildes=uint8, returns=int8)
dup             = ria_op($12, fildes=uint8, returns=int8)
dup2            = ria_op($13, fildes=int16, fildes2=uint8, returns=int8)

; Files by name
f_stat          = ria_op($1F, path="string", returns=int8, pop=f_stat_t)
remove          = ria_op($1B, name="string", returns=int8)
rename          = ria_op($1C, oldname="string", newname="string", returns=int8)
f_chmod         = ria_op($26, path="string", attr=uint8, mask=uint8, returns=int8)
f_utime         = ria_op($27, path="string", fdate=uint16, ftime=uint16, crdate=uint16, crtime=uint16,
                    returns=int8)

; Directories and drives
f_opendir       = ria_op($20, name="string", returns=int8)
f_readdir       = ria_op($21, dirdes=uint8, returns=int8, pop=f_stat_t)
f_closedir      = ria_op($22, dirdes=uint8, returns=int8)
f_telldir       = ria_op($23, dirdes=uint8, returns=int32)
f_seekdir       = ria_op($24, loc=int32, dirdes=uint8, returns=int8)
f_rewinddir     = ria_op($25, dirdes=uint8, returns=int8)
f_mkdir         = ria_op($28, name="string", returns=int8)
chdir           = ria_op($29, name="string", returns=int8)
getcwd          = ria_op($2B, returns=uint8, pop="string")
f_setlabel      = ria_op($2C, name="string", returns=int8)
f_getlabel      = ria_op($2D, drive="string", returns=int8, pop="string")
f_getfree       = ria_op($2E, drive="string", returns=int8, pop=(uint32, uint32))   ; free, and in all

; The line editor
ria_rln_lastkey = ria_op($30, returns=int8, pop=(uint8, "string"))      ; the action, and the key
ria_rln_peek    = ria_op($31, returns=uint8, pop=(uint8, "string"))     ; the cursor, and the text
ria_rln_poke    = ria_op($32, poke="string", returns=int8)

; Time, in seconds as an int64, or as a tm
time            = ria_op($3F, returns=int8, pop=int64)
time_set        = ria_op($3E, time=int64, returns=int8)
gmtime          = ria_op($3A, time=int64, returns=int8, pop=tm)
localtime       = ria_op($3B, time=int64, returns=int8, pop=tm)
mktime          = ria_op($3C, tm=tm, returns=int8, pop=int64)
strftime        = ria_op($3D, tm=tm, format="string", returns=int16, pop="string")

; The files that are open when a program starts
STDIN       = 0
STDOUT      = 1
STDERR      = 2

; Why an operation failed, as RIA_ERRNO has it. A program that uses these
; numbers selects them first:
;
;         ria_attr_set #2, #RIA_ATTR_ERRNO_OPT
;
; Until then, RIA_ERRNO is $FFFF after every failure.
ENOENT      = 2
EINTR       = 4
EIO         = 5
ENOEXEC     = 8
EBADF       = 9
EAGAIN      = 11
ENOMEM      = 12
EACCES      = 13
EBUSY       = 16
EEXIST      = 17
ENODEV      = 19
EINVAL      = 22
EMFILE      = 24
ENOSPC      = 28
ESPIPE      = 29
EDOM        = 33
ERANGE      = 34
ENOSYS      = 38
EILSEQ      = 84
EUNKNOWN    = 85
