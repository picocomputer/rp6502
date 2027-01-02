; Tests: a ROM prints a line for each, and keeps the lines in extended RAM
; too, for a machine whose console a test cannot read.
;
;         test    "lseek.end"
;         f_lseek #-4, #SEEK_END, fd
;         expect  value=4348
;
; prints one of these:
;
;         FILETEST lseek.end PASS
;         FILETEST lseek.end FAIL got=EBADF want=ok=4348
;         FILETEST lseek.end SKIP needs open.rd
;
; A test has any number of expect lines, and the first one that is wrong ends
; it. It ends where the next test or a section begins, and begins with an empty
; XSTACK.

.once

.segment ZEROPAGE, at=$00, init=res
.segment CODE
.segment TESTS                          ; what each test expects
.segment BUFFERS, init=res

.weak
PREFIX  = "FILETEST"                    ; what each line begins with
.end
LOG     = $8000                         ; the lines, with a 0 after the last
LOG_END = $FF00
STATUS  = $FF00                         ; not 0 when all is done

ANY, VALUE, RANGE, FAILS = 0, 1, 2, 3

.struct Test
name:   .res    2
passed: .res    uint8
needs:  .res    uint8                   ; how many, and after it their addresses
.end

.struct Right                           ; what is expected
kind:   .res    uint8
digits: .res    uint8                   ; of a value in hex, or 0 for decimal
low:    .res    4                       ; or the value, or the errno
high:   .res    4
.end

tests = []                              ; the names of all, in order
needed = []                             ; what every test needs now
running = []                            ; the test that these lines are in


def label(name):
    return name.replace(".", "_")


; The tests after this need others to have passed: needs "open.rd"
def needs(*names):
    needed[:] = names


; Ends the test before it, and closes every file.
def section():
    end_test()
    needs()
    asm("jsr close_all")


def test(name, needs=None):
    end_test()
    before = [*needed, *([needs] if needs else [])]
    tests.append(name)
    running.append(label(name))
    asm("""
    .in TESTS
    {"test_" + running[0]}:
            .word   text
            .byte   0, len(before)
    .for other in before
            .word   {"test_" + label(other)}
    .end
    text:   .byte   name, 0
    .end
            lda     #<{"test_" + running[0]}
            ldx     #>{"test_" + running[0]}
            jsr     test_begin
            jcs     {"after_" + running[0]}
    """)


def end_test():
    if running:
        asm("""
                jsr     test_passed
        {"after_" + running[0]}:
        """)
        running.clear()


; What an operation returned, in A and X: expect value=100, or low= and high=
; for a range, or fails= an errno. Without any of these it has to succeed. With
; at= the number is in memory there. A and X are kept.
def expect(value=None, low=0, high=0, fails=0, digits=0, at=None, size=4):
    if at is None:
        asm("jsr take_result")
    else:
        for i in range(4):
            if i < size:
                asm("""
                    lda     at+i
                    sta     chk_value+i
                """)
            else:
                asm("        stz     chk_value+i")
    kind = FAILS if fails else VALUE if value is not None else RANGE if high else ANY
    first = fails or value or low
    asm("""
    .in TESTS
    right:  .byte   kind, digits
            .uint32 first & $FFFFFFFF, high & $FFFFFFFF
    .end
            lda     #<right
            ldx     #>right
            jsr     check_result
            jcs     {"after_" + running[0]}
    """)


; The same bytes in two places in memory, up to 512.
def expect_same(first, second, count):
    asm("""
            lda     #<first
            ldx     #>first
            sta     chk_one
            stx     chk_one+1
            lda     #<second
            ldx     #>second
            sta     chk_two
            stx     chk_two+1
            lda     #<count
            ldx     #>count
            jsr     compare
            jcs     {"after_" + running[0]}
    """)


; The same in extended RAM, up to 64 KB.
def expect_same_xram(first, second, count):
    asm("""
            lda     #<first
            ldx     #>first
            sta     RIA_ADDR0
            stx     RIA_ADDR0+1
            lda     #<second
            ldx     #>second
            sta     RIA_ADDR1
            stx     RIA_ADDR1+1
            lda     #<count
            ldx     #>count
            jsr     compare_xram
            jcs     {"after_" + running[0]}
    """)


; The flags after a cmp or an and.
def expect_equal():
    asm("""
            jsr     flag_equal
            jcs     {"after_" + running[0]}
    """)


def expect_not_equal():
    asm("""
            jsr     flag_not_equal
            jcs     {"after_" + running[0]}
    """)


; Text to the line: line "BEGIN ", or the text at a label
def line(text):
    if isinstance(text, str):
        asm("""
        .in TESTS
        constant: .byte text, 0
        .end
            lda     #<constant
            ldx     #>constant
            jsr     line_text
        """)
    else:
        asm("""
            lda     #<text
            ldx     #>text
            jsr     line_text
        """)


.segment ZEROPAGE
tst:        .res 2                      ; the Test
chk:        .res 2                      ; the Right
chk_text:   .res 2
chk_one:    .res 2
chk_two:    .res 2
chk_value:  .res int32                  ; what the operation returned
chk_errno:  .res uint8                  ; why it failed, or 0
chk_number: .res uint32
chk_digits: .res uint8
chk_count:  .res uint8
chk_length: .res uint8                  ; of the line
chk_log:    .res 2
passes:     .res uint8
fails:      .res uint8
skips:      .res uint8

.segment BUFFERS
chk_line:   .res 256

.segment CODE
; Empties the log. The status is 0 while it runs.
log_start:
        lda     #<LOG
        sta     chk_log
        lda     #>LOG
        sta     chk_log+1
        lda     #0

; A to the status.
log_status:
        ldx     #<STATUS
        stx     RIA_ADDR1
        ldx     #>STATUS
        stx     RIA_ADDR1+1
        sta     RIA_RW1
        rts

; The Test at A and X begins. C set: it is skipped.
test_begin:
        stz     RIA_OP          ; empties XSTACK
        sta     tst
        stx     tst+1
        ldy     #Test.passed
        lda     #0
        sta     (tst),y
        ldy     #Test.needs
        lda     (tst),y
        sta     chk_count
@next:  dec     chk_count
        bmi     @run
        iny
        lda     (tst),y
        sta     chk_one
        iny
        lda     (tst),y
        sta     chk_one+1
        phy
        ldy     #Test.passed
        lda     (chk_one),y
        ply
        cmp     #0
        bne     @next
        inc     skips
        jsr     line_name
        line    "SKIP needs "
        lda     (chk_one)
        pha
        ldy     #1
        lda     (chk_one),y
        tax
        pla
        jsr     line_text
        jsr     line_end
        sec
        rts
@run:   clc
        rts

test_passed:
        inc     passes
        ldy     #Test.passed
        lda     #1
        sta     (tst),y
        jsr     line_name
        line    "PASS"
        jmp     line_end

; What an operation returned, in A and X, and RIA_SREG if it is 32 bits.
take_result:
        sta     chk_value
        stx     chk_value+1
        ldy     RIA_OP
.for number in (f_lseek.op, $1A, f_telldir.op, ria_attr_get.op)      ; $1A is f_lseek for cc65
        cpy     #number
        beq     @long
.end
        stz     chk_value+2
        stz     chk_value+3
        cpx     #$80            ; the sign
        bra     @end
@long:  ldy     RIA_SREG
        sty     chk_value+2
        ldy     RIA_SREG+1
        sty     chk_value+3
        cpy     #$80
@end:   stz     chk_errno
        bcc     :+
        ldy     RIA_ERRNO
        sty     chk_errno
:       rts

; Whether chk_value or chk_errno is what the Right at A and X says. C set: it
; is not, and the test has failed. A and X are the value then or now.
check_result:
        sta     chk
        stx     chk+1
        ldy     #Right.kind
        lda     (chk),y
        cmp     #FAILS
        bne     :+
        ldy     #Right.low
        lda     (chk),y
        cmp     chk_errno
        bne     @fail
        bra     @right
:       ldx     chk_errno
        bne     @fail
        cmp     #ANY
        beq     @right
        ldy     #Right.low
        jsr     @bound          ; chk_value - low
        bcc     @fail
        ldy     #Right.kind
        lda     (chk),y
        cmp     #RANGE
        beq     @range
        jsr     @zero
        bne     @fail
        bra     @right
@range: ldy     #Right.high
        jsr     @bound
        bcc     @right
        jsr     @zero
        bne     @fail
@right: lda     chk_value
        ldx     chk_value+1
        clc
        rts

@zero:  lda     chk_number
        ora     chk_number+1
        ora     chk_number+2
        ora     chk_number+3
        rts

; chk_value less the number at Y, to chk_number. C clear: it is below.
@bound: ldx     #0
        sec
:       lda     chk_value,x
        sbc     (chk),y
        sta     chk_number,x
        iny
        inx
        txa
        eor     #4              ; (cpx would change C)
        bne     :-
        rts

@fail:  inc     fails
        jsr     line_name
        line    "FAIL got="
        lda     chk_errno
        beq     :+
        jsr     line_errno
        bra     @want
:       line    "ok"
        ldy     #Right.kind
        lda     (chk),y
        beq     @want
        cmp     #FAILS
        beq     @want
        ldx     #3
:       lda     chk_value,x
        sta     chk_number,x
        dex
        bpl     :-
        jsr     line_equals
@want:  line    " want="
        ldy     #Right.kind
        lda     (chk),y
        cmp     #FAILS
        bne     :+
        ldy     #Right.low
        lda     (chk),y
        jsr     line_errno
        bra     @end
:       pha
        line    "ok"
        pla
        beq     @end
        pha
        ldy     #Right.low
        jsr     @load
        jsr     line_equals
        pla
        cmp     #RANGE
        bne     @end
        line    ".."
        ldy     #Right.high
        jsr     @load
        jsr     line_number
@end:   jsr     line_end
        sec
        rts

@load:  ldx     #0
:       lda     (chk),y
        sta     chk_number,x
        iny
        inx
        cpx     #4
        bne     :-
        rts

; Compares A and X bytes of chk_one and chk_two. C set: they differ, and the
; test has failed.
compare:
        stx     chk_count
        tax
@next:  txa
        ora     chk_count
        beq     @end
        lda     (chk_one)
        cmp     (chk_two)
        beq     :+
        bra     test_differs
:       inc     chk_one
        bne     :+
        inc     chk_one+1
:       inc     chk_two
        bne     :+
        inc     chk_two+1
:       txa
        bne     :+
        dec     chk_count
:       dex
        bra     @next
@end:   clc
        rts

flag_equal:
        beq     test_same
        bra     test_differs
flag_not_equal:
        beq     test_differs
test_same:
        clc
        rts

test_differs:
        inc     fails
        jsr     line_name
        line    "FAIL got=mismatch want=ok"
        jsr     line_end
        sec
        rts

; Compares A and X bytes of extended RAM at the two portals. C as above.
compare_xram:
        tay
        lda     #1
        sta     RIA_STEP0
        sta     RIA_STEP1
        tya
        beq     :+
        inx                     ; for the bytes that Y counts
:       lda     RIA_RW0
        cmp     RIA_RW1
        bne     test_differs
        dey
        bne     :-
        dex
        bne     :-
        clc
        rts

; Closes all but the console's three descriptors, and every directory.
close_all:
        lda     #3
        sta     chk_count
:       close_file chk_count
        inc     chk_count
        lda     chk_count
        cmp     #16
        bne     :-
        stz     chk_count
:       f_closedir chk_count
        inc     chk_count
        lda     chk_count
        cmp     #8
        bne     :-
        rts

; Counts nothing passed, failed or skipped.
tests_begin:
        stz     passes
        stz     fails
        stz     skips
        rts

; The line DONE pass=N fail=N skip=N
tests_done:
        jsr     line_begin
        line    "DONE pass="
        lda     passes
        jsr     line_byte
        line    " fail="
        lda     fails
        jsr     line_byte
        line    " skip="
        lda     skips
        jsr     line_byte
        jmp     line_end

line_byte:
        sta     chk_number
        stz     chk_number+1
        stz     chk_number+2
        stz     chk_number+3
        jmp     line_decimal

; Begins a line, and with it the name of the test.
line_name:
        jsr     line_begin
        lda     (tst)
        pha
        ldy     #1
        lda     (tst),y
        tax
        pla
        jsr     line_text
        lda     #' '
        bra     line_char

line_begin:
        stz     chk_length
        line    PREFIX + " "
        rts

; The text at A and X.
line_text:
        sta     chk_text
        stx     chk_text+1
        ldy     #0
:       lda     (chk_text),y
        beq     :+
        jsr     line_char
        iny
        bne     :-
:       rts

; The character in A. Y is kept. A line has 254 at most.
line_char:
        ldx     chk_length
        cpx     #254
        beq     :+
        sta     chk_line,x
        inc     chk_length
:       rts

; = and chk_number as the Right has it.
line_equals:
        lda     #'='
        jsr     line_char
line_number:
        ldy     #Right.digits
        lda     (chk),y
        beq     line_decimal
        lsr
        tay                     ; bytes, high one first
:       phy
        lda     chk_number-1,y
        jsr     line_hex
        ply
        dey
        bne     :-
        rts

line_hex:
        pha
        lsr
        lsr
        lsr
        lsr
        jsr     @digit
        pla
        and     #$0F
@digit: ora     #'0'
        cmp     #'9'+1
        bcc     line_char
        adc     #'A'-'9'-2      ; (C=1)
        bra     line_char

; chk_number in decimal. The digits come out last one first.
line_decimal:
        lda     #0
        pha                     ; marks the end
@digit: ldx     #32             ; chk_number / 10, and the rest in A
        lda     #0
@bit:   asl     chk_number
        rol     chk_number+1
        rol     chk_number+2
        rol     chk_number+3
        rol
        cmp     #10
        bcc     :+
        sbc     #10
        inc     chk_number
:       dex
        bne     @bit
        ora     #'0'
        pha
        lda     chk_number
        ora     chk_number+1
        ora     chk_number+2
        ora     chk_number+3
        bne     @digit
:       pla
        beq     :+
        jsr     line_char
        bra     :-
:       rts

; The name of the errno in A, or e and its number.
line_errno:
        ldx     #0
@next:  cmp     errnos,x
        beq     @found
        inx
        cpx     #len(ERRNOS)
        bne     @next
        stz     chk_number+1
        stz     chk_number+2
        stz     chk_number+3
        sta     chk_number
        lda     #'e'
        jsr     line_char
        bra     line_decimal
@found: lda     errno_low,x
        pha
        lda     errno_high,x
        tax
        pla
        jmp     line_text

; Ends the line: to the log, and to the console.
line_end:
        ldx     chk_length
        lda     #'\n'
        sta     chk_line,x
        inc     chk_length
        lda     chk_log
        sta     RIA_ADDR1
        lda     chk_log+1
        sta     RIA_ADDR1+1
        lda     #1
        sta     RIA_STEP1
        ldx     #0
:       lda     chk_line,x
        sta     RIA_RW1
        inx
        cpx     chk_length
        bne     :-
        stz     RIA_RW1
        clc
        lda     chk_log
        adc     chk_length
        sta     chk_log
        bcc     :+
        inc     chk_log+1
:       xstack_drop
        xstack_push chk_line, uint8(chk_length)
        write_xstack #1
        rts

.segment TESTS
ERRNOS  = ["ENOENT", "EINTR", "EIO", "ENOEXEC", "EBADF", "EAGAIN", "ENOMEM", "EACCES", "EBUSY", "EEXIST", "ENODEV",
           "EINVAL", "EMFILE", "ENOSPC", "ESPIPE", "EDOM", "ERANGE", "ENOSYS", "EILSEQ", "EUNKNOWN"]
errnos:
.for name in ERRNOS
        .byte   {name}
.end
errno_low:
        .byte   [<(errno_names + sum(len(n) + 1 for n in ERRNOS[:i])) for i in range(len(ERRNOS))]
errno_high:
        .byte   [>(errno_names + sum(len(n) + 1 for n in ERRNOS[:i])) for i in range(len(ERRNOS))]
errno_names:
        .byte   [(name, 0) for name in ERRNOS]
.segment CODE
