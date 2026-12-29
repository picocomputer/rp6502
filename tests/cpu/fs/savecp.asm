; Writes a file on SAVE: in code page 850 and opens it to read. The script
; then sets go: to 1 for code page 437, and to 2 to read the open file.

.include "test.inc"

; $9B is o-slash in 850 and the cent sign in 437, the page the machine starts
; in, so the name is another name in either page.
.macro push_name
        push    "SAVE:/", $9B, ".dat"
.end

        * = $0200
go:     .res 1
fd:     .res 1
count:  .res 2                  ; what the read returned
errno:  .res 1
text:   .res 2                  ; and what it read

        * = $0300
start:  push    <850, >850
        call    RIA_OP_ATTR_SET, RIA_ATTR_CODE_PAGE
        push_name
        call    RIA_OP_OPEN, O_WRONLY | O_CREAT | O_TRUNC
        sta     fd
        push    "hi"
        call_on fd, RIA_OP_WRITE_XSTACK
        call_on fd, RIA_OP_CLOSE

        push_name
        call    RIA_OP_OPEN, O_RDONLY
        sta     fd
        say     "ready\r\n"

wait:   lda     go
        beq     wait
        cmp     #1
        bne     read
        stz     go
        push    <437, >437
        call    RIA_OP_ATTR_SET, RIA_ATTR_CODE_PAGE
        say     "in 437\r\n"
        bra     wait

read:   push    <8, >8
        call_on fd, RIA_OP_READ_XSTACK
        sta     count
        stx     count+1
        lda     RIA_ERRNO
        sta     errno
        lda     RIA_XSTACK
        sta     text
        lda     RIA_XSTACK
        sta     text+1
        exit    0

def test_savecp(emu):
    emu(r"""
        # A savestate taken with a file open on SAVE: whose name is in code page
        # 850 reopens it on load, though 437 is in force when it loads: FatFs has
        # the saved page back before the file's name is taken in it.

        wait "ready\r\n"
        state save "cp.sst"
        poke go 1
        wait "in 437\r\n"
        state load "cp.sst"
        poke go 2
        wait exit
        expect exit 0
        peek count 2 0
        peek errno 0
        """)
    assert emu["text", 2] == b"hi"
