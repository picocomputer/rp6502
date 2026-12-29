; Prints the code page in force, A then X, for test_vidregs's fontstore cases.
; Built with KEPT=1 it first sets pages, and prints the answer to each: 866
; with the call and through the attribute, and pages the fonts do not have,
; 999 with the call and 1252 through the attribute.

.include "test.inc"

.weak
KEPT = 0
.end

OP_CODE_PAGE = $03              ; sets a code page, and returns the one in force

.macro set_by_call page
        store   RIA_A, <page
        store   RIA_X, >page
        call    OP_CODE_PAGE
        jsr     print_ax
.end

.macro set_by_attribute page
        stz     RIA_XSTACK
        stz     RIA_XSTACK
        store   RIA_XSTACK, >page
        store   RIA_XSTACK, <page
        call    RIA_OP_ATTR_SET, RIA_ATTR_CODE_PAGE
        jsr     print_ax
.end

        * = $0200
start:
.if KEPT
        set_by_call 866
        set_by_call 999
        set_by_attribute 866
        set_by_attribute 1252
.end
        call    RIA_OP_ATTR_GET, RIA_ATTR_CODE_PAGE
        jsr     print_ax
        stp

print_ax:
        jsr     putc
        txa
        jmp     putc
