; Prints the code page in force, A then X, for test_vidregs's fontstore cases.
; Built with KEPT=1 it first sets pages, and prints the answer to each: 866
; with the call and through the attribute, and pages the fonts do not have,
; 999 with the call and 1252 through the attribute.

.include "test.inc"

.weak
KEPT = 0
.end

; Sets a code page, and returns the one in force
code_page = ria_op($03, page=uint16, returns=uint16)

        .org $0200
reset:
.if KEPT
        code_page #866
        jsr     print_ax
        code_page #999
        jsr     print_ax
        ria_attr_set #866, #RIA_ATTR_CODE_PAGE
        jsr     print_ax
        ria_attr_set #1252, #RIA_ATTR_CODE_PAGE
        jsr     print_ax
.end
        ria_attr_get #RIA_ATTR_CODE_PAGE
        jsr     print_ax
        stp

print_ax:
        jsr     putc
        txa
        jmp     putc
