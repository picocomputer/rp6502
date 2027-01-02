; The console's terminal on the RIA follows the VGA's through its size
; changes, keeps its width when a program sets the line editor's, and answers
; the queries. Each answer is printed as "=" and its bytes in hex, which moves
; the cursor down two rows. The last line is "done".
;
; SIZE_ANSWERS in terminal.py has the answers that are right.

.include "test.inc"

.segment ZEROPAGE, at=$00, init=none

; Asks the terminal for its size, or where the cursor is.
.macro ask query
        say     query
        jsr     print_answer
.end

SIZE   = "\33[18t"
CURSOR = "\33[6n"

.segment CODE
reset:  ask     SIZE

        ; The 320x240 canvas, with mode 0 over all of it, and then 22 rows.
        xreg    1, 0, 0, 1, 0, 0, 0, 0
        ask     SIZE
        xreg    1, 0, 1, 0, 0, 0, 176
        ask     SIZE
        say     "\r\n" * 30 + "ab"
        ask     CURSOR

        ; The console's canvas again.
        xreg    1, 0, 0, 0
        ask     SIZE

        ; The line editor's width is not the terminal's: the terminal keeps
        ; its 80 columns, and the cursor stops at the last of them.
        ria_attr_set #132, #RIA_ATTR_RLN_WIDTH
        ask     SIZE
        say     "\33[1;100H"
        ask     CURSOR
        ria_attr_set #0, #RIA_ATTR_RLN_WIDTH
        ask     CURSOR

        ; Quiet, so there is no answer, and not quiet.
        ria_attr_set #1, #RIA_ATTR_TERM_QUIET
        ask     CURSOR
        ria_attr_set #0, #RIA_ATTR_TERM_QUIET
        ask     CURSOR

        say     "\33c\r\ndone\r\n"
        ria_exit #0

print_answer:
        jsr     read_answer
        say     "\r\n="
        ldx     #0
@next:  cpx     length
        beq     @end
        lda     answer,x
        jsr     puthex
        inx
        bra     @next
@end:   say     "\r\n"
        rts

.include "answer.inc"
