; filetest.rp6502: one ROM that calls every file and directory operation of the
; API on a drive, and prints a line for each test. run.py starts it on a
; machine and judges what it prints against expect.py; README.md tells how.
;
;         filetest.rp6502 [<target>]
;
; The target is a directory: SAVE:, FS:/abs/work, MSC0:/ and so on. With one,
; the ROM runs its tests there and exits with 0 when none failed, else 1.
; Without one, it runs them in the working directory, then on SAVE: when the
; working directory is elsewhere, then prints FILETEST AGAIN? and reads a line:
; an empty one runs the same again, a target runs that one, and q or the end of
; input exits.
;
; What it makes in the target has the names of temporary files: a directory
; TEMPTEST holding TEMP1.TMP to TEMP3.TMP, and a directory TEMPDIR with
; TEMP4.TMP in it. It deletes any that it finds before it starts, and all of
; them at the end.

.include "rp6asm.inc"

.include "expect.inc"

; The version of the line format, the 2 of BEGIN 2.
FORMAT      = 2

BASE        = "TEMPTEST"
FILE_A      = "TEMP1.TMP"
FILE_B      = "TEMP2.TMP"
FILE_C      = "TEMP3.TMP"
SUBDIR      = "TEMPDIR"
SUBFILE     = "TEMP4.TMP"
LABEL       = "TEMPTEST"                ; of the drive SAVE:, for a moment

; Attributes of a file
AM_RDO      = $01                       ; read-only
AM_HID      = $02                       ; hidden
AM_SYS      = $04                       ; system
AM_DIR      = $10                       ; a directory
AM_ARC      = $20                       ; changed

; What it writes to file A
A_XSTACK    = 256
A_XRAM      = 4096
A_SIZE      = A_XSTACK + A_XRAM
GAP         = 1000
RDWR        = 64
COPY        = 8192
BLOCK       = 512
ROM_READ    = 300

; 2020-01-02 03:04:06 and 2019-05-06 07:08:10, as FAT has them
MDATE       = (2020 - 1980) << 9 | 1 << 5 | 2
MTIME       = 3 << 11 | 4 << 5 | 6 // 2
CRDATE      = (2019 - 1980) << 9 | 5 << 5 | 6
CRTIME      = 7 << 11 | 8 << 5 | 10 // 2

; Numbers of operations that only older programs use
errno_opt   = ria_op($06, option=uint8, returns=int8)
f_lseek_cc65 = ria_op($1A, offset=int32, whence=int8, fildes=uint8, returns=int32, SEEK_CUR=0, SEEK_END=1, SEEK_SET=2)
chdrive     = ria_op($2A, name="string", returns=int8)

; The payload: bytes in which a shift by any distance shows.
def pattern(count):
    return bytes((i * 7 + (i >> 8) * 37 + 3) & 0xFF for i in range(count))

.asset "payload"
        .byte   pattern(384)
.end

.segment PAYLOAD, in=XRAM
payload: .byte  pattern(COPY)
.segment COPIED, in=XRAM
copied: uint8 * COPY

.segment TESTS
head:   .byte   pattern(512)            ; how the payload begins, in RAM
exec_table: .word 4, 0                  ; the argv of a program with no arguments
slash:  .byte   "/", 0
save:   .byte   "SAVE:", 0

tail:   .byte   "/" + BASE, 0
name_a: .byte   FILE_A, 0
name_base: .byte BASE, 0
name_sub: .byte SUBDIR, 0
label_test: .byte LABEL, 0

.segment ZEROPAGE
fd_a:   uint8
fd_b:   uint8
fd_x:   uint8
des:    uint8
is_save: uint8                          ; whether the target is on SAVE:
failed: uint8                           ; whether a run had a failure
count:  uint8
place:  uint16
rounds: uint8
last:   uint8
first:  uint8
second: uint8
clean_errno: uint8
label_length: uint8
source: uint16                          ; where the text routines read
into:   uint16                          ; and write

.segment BUFFERS
target: uint8 * 256
drive:  uint8 * 256                     ; of the target, as SAVE:
base:   uint8 * 256                     ; the paths of what it makes
file_a: uint8 * 256
file_b: uint8 * 256
file_c: uint8 * 256
sub:    uint8 * 256
file_d: uint8 * 256                     ; in sub
path:   uint8 * 256
cwd_start: uint8 * 256                  ; the working directory at the start
cwd_drive: uint8 * 256                  ; and that of the target's drive
cwd:    uint8 * 256
label_old: uint8 * 16
label_new: uint8 * 16
typed:  uint8 * 256
args:   uint8 * 512
got:    uint8 * 512
entry:  f_stat_t

.segment CODE

; Loads an address: point from, target
.macro point pointer, address
        lda     #<address
        sta     pointer
        lda     #>address
        sta     pointer+1
.end

; Copies a text: copy target, save
.macro copy to_text, from_text
        point   into, to_text
        point   source, from_text
        jsr     copy_text
.end

; Two texts in one: join path, drive, "x"
def join(to_text, first_text, second_text):
    asm("""
        copy    to_text, first_text
    """)
    add_text(second_text)


; A path in a directory: path_of file_a, base, "TEMP1.TMP"
def path_of(to_text, directory, name):
    asm("""
        copy    to_text, directory
        jsr     add_slash
    """)
    add_text(name)


; Text, or the label of one, after what was copied.
def add_text(text):
    if isinstance(text, str):
        asm("""
        .in TESTS
        constant: .byte text, 0
        .end
            point   source, constant
            jsr     copy_text
        """)
    else:
        asm("""
            point   source, text
            jsr     copy_text
        """)


; Starts the ROM at a path, with no arguments. It is never to succeed.
def exec_of(path: raw):
    ria_string(path)
    asm("""
        xstack_push exec_table, #4
        ria_exec
    """)


reset:  ldx     #$FF
        txs
        jsr     log_start
        errno_opt #2
        jsr     get_target
        getcwd
        xstack_pop cwd_start, #256     ; (what is not there reads as 0)
        lda     target
        beq     defaults
        jsr     run_target
        lda     #1
        jsr     log_status
        ria_exit failed

defaults:
        copy    target, cwd_start
        jsr     run_target
        lda     is_save
        bne     again
        copy    target, save
        jsr     run_target
again:  lda     #2
        jsr     log_status
        jsr     line_begin
        line    "AGAIN?"
        jsr     line_end
        xstack_drop
        read_xstack #255, #STDIN
        jmi     stop
        tay
        jeq     stop
        xstack_pop typed
        ldx     #$FF                    ; it ends at its first control character
:       inx
        lda     typed,x
        cmp     #' '
        bcs     :-
        stz     typed,x
        lda     #0
        jsr     log_status
        lda     typed
        jeq     defaults
        cmp     #'q'
        bne     :+
        lda     typed+1
        beq     stop
:       copy    target, typed
        jsr     run_target
        jmp     again
stop:   ria_exit #0

; argv[1] to the target, or nothing.
get_target:
        stz     target
        xstack_drop
        argv
        bmi     @end
        xstack_pop args
        lda     args
        ora     args+1
        beq     @end
        lda     args+2
        ora     args+3
        beq     @end
        point   into, target
        clc
        lda     args+2
        adc     #<args
        sta     source
        lda     args+3
        adc     #>args
        sta     source+1
        jmp     copy_text
@end:   rts

; source to into, with its 0. into is at that 0 then.
copy_text:
        ldy     #0
:       lda     (source),y
        sta     (into),y
        beq     :+
        iny
        bne     :-
:       tya
        clc
        adc     into
        sta     into
        bcc     :+
        inc     into+1
:       rts

; A / at into, unless the text before it ends in one or is a drive.
add_slash:
        lda     into
        bne     :+
        dec     into+1
:       dec     into
        lda     (into)
        inc     into
        bne     :+
        inc     into+1
:       cmp     #':'
        beq     :+
        cmp     #'/'
        beq     :+
        cmp     #'\\'
        beq     :+
        lda     #'/'
        sta     (into)
        inc     into
        bne     :+
        inc     into+1
:       rts

; The drive of the target, or of the working directory when it has none.
get_drive:
        point   source, target
        jsr     @copy
        bcs     :+
        point   source, cwd_start
        jsr     @copy
        bcs     :+
        stz     drive
:       stz     is_save
        ldx     #0
:       lda     drive,x
        beq     @end
        cmp     #'a'
        bcc     @same
        and     #$DF                    ; to a capital
@same:  cmp     save,x
        bne     @end
        inx
        bra     :-
@end:   cpx     #len("SAVE:")
        bne     :+
        inc     is_save
:       rts

@copy:  ldy     #0                      ; C set: there is one
@next:  lda     (source),y
        beq     @none
        cmp     #'/'
        beq     @none
        cmp     #'\\'
        beq     @none
        sta     drive,y
        iny
        cmp     #':'
        bne     @next
        lda     #0
        sta     drive,y
        rts                             ; (C=1)
@none:  clc
        rts

; Z set: source and into are the same text.
same_text:
        ldy     #0
:       lda     (source),y
        cmp     (into),y
        bne     :+
        cmp     #0
        beq     :+
        iny
        bne     :-
:       rts

; Compares two texts: expect_same_text cwd, cwd_start
.macro expect_same_text one, other
        point   source, one
        point   into, other
        jsr     same_text
        expect_equal
.end

; The entry of a path: stat_of file_a
.macro stat_of name
        xstack_drop
        f_stat  name
        expect
        xstack_pop entry, #sizeof(entry)
.end

; The attributes in the entry, of these bits: expect_bits AM_DIR, value=AM_DIR
.macro expect_bits bits, value
        lda     entry.fattrib
        and     #bits
        cmp     #value
        expect_equal
.end

; Ten bytes in a new file: write_ten file_c
.macro write_ten name
        open_file name, #O_WRONLY | O_CREAT | O_TRUNC
        expect  low=3, high=15
        sta     fd_x
        xstack_push "0123456789"
        write_xstack fd_x
        expect  value=10
        close_file fd_x
.end

; The next entry of dir: A is 1 for TEMP1.TMP, 2 for TEMPDIR, 0 at the end, and
; 4 for any other.
.macro read_entry
        xstack_drop
        f_readdir des
        expect
        xstack_pop entry, #sizeof(entry)
        jsr     entry_kind
.end


; All the tests, on the target.
run_target:
        jsr     tests_begin
        stz     failed
        jsr     get_drive
        jsr     close_all

        path_of base, target, BASE
        path_of file_a, base, FILE_A
        path_of file_b, base, FILE_B
        path_of file_c, base, FILE_C
        path_of sub, base, SUBDIR
        path_of file_d, sub, SUBFILE

; A drive keeps its own working directory when another one is made current, so
; chdir.back puts back that of the target's drive too.
        xstack_drop
        chdir   drive
        getcwd
        xstack_pop cwd_drive, #256
        chdir   cwd_start

; What a run that was stopped has left. Errors do not matter here.
.for name in (file_a, file_b, file_c)
        f_chmod name, #0, #AM_RDO | AM_HID | AM_SYS
.end
.for name in (file_d, sub, file_a, file_b, file_c, base)
        remove  name
.end

        jsr     line_begin
        line    f"BEGIN {FORMAT} target="
        line    target
        line    " drive="
        line    drive
        line    " cwd="
        line    cwd_start
        jsr     line_end

; ---- Paths

        section

        test    "cwd.get"
        getcwd
        expect
        xstack_pop cwd, #256
        ldx     #0                      ; its drive ends in a colon, before any /
:       lda     cwd,x
        beq     :+
        cmp     #'/'
        beq     :+
        inx
        cmp     #':'
        bne     :-
        cpx     #1                      ; and has a name
:       expect_not_equal

        test    "stat.root"
        join    path, drive, slash
        stat_of path
        expect_bits AM_DIR, value=AM_DIR

        test    "stat.drivecase"
        join    path, drive, slash
        ldx     #0
@lower: lda     path,x
        beq     @stat
        cmp     #'A'
        bcc     :+
        cmp     #'Z'+1
        bcs     :+
        ora     #$20
        sta     path,x
:       inx
        bra     @lower
@stat:  f_stat  path
        expect

        test    "stat.bare"
        f_stat  drive
        expect  fails=EINVAL

        test    "stat.missing"
        path_of path, base, "NOPE"
        f_stat  path
        expect  fails=ENOENT

        test    "stat.badchar"
        path_of path, base, "a?b"
        f_stat  path
        expect  fails=EINVAL

        test    "open.badchar"          ; a name FAT cannot hold, on every drive
        join    path, file_a, "?"
        open_file path, #O_WRONLY | O_CREAT
        expect  fails=EINVAL

        test    "stat.toolong"          ; 300 characters
        stz     RIA_XSTACK
        lda     #'a'
        ldx     #150
:       sta     RIA_XSTACK
        sta     RIA_XSTACK
        dex
        bne     :-
        lda     #f_stat.op
        sta     RIA_OP
        jsr     RIA_SPIN
        expect  fails=EINVAL

        test    "open.empty"
        open_file "", #O_RDONLY
        expect  fails=ENOENT

        test    "open.nodrive"
        open_file "QQ:x", #O_RDONLY
        expect  fails=ENODEV

        test    "mkdir.base"
        f_mkdir base
        expect

        test    "mkdir.exists", needs="mkdir.base"
        f_mkdir base
        expect  fails=EEXIST

        test    "chdir.base", needs="mkdir.base"
        chdir   base
        expect

        test    "cwd.base", needs="chdir.base"
        getcwd
        expect
        sta     count
        xstack_pop cwd, #256
        lda     count                   ; it ends in /TEMPTEST
        sec
        sbc     #len("/" + BASE)
        tay
        ldx     #0
:       lda     cwd,y
        cmp     tail,x
        bne     :+
        iny
        inx
        cpx     #len("/" + BASE) + 1
        bne     :-
:       expect_equal

        test    "chdir.missing", needs="chdir.base"
        chdir   "NOPE"
        expect  fails=ENOENT

        test    "chdir.rom"
        chdir   "ROM:"
        expect  fails=ENODEV

        test    "chdir.back"
        lda     cwd_drive
        beq     :+
        chdir   cwd_drive
        expect
:       chdir   cwd_start
        expect
        getcwd
        expect
        xstack_pop cwd, #256
        expect_same_text cwd, cwd_start

; ---- Files

        section

        test    "open.noflags"
        open_file file_a, #0
        expect  fails=EINVAL

        test    "open.missing"
        open_file file_a, #O_RDONLY
        expect  fails=ENOENT

        test    "open.nodir"
        path_of path, base, "NOPE/X.TMP"
        open_file path, #O_WRONLY | O_CREAT
        expect  fails=ENOENT

        test    "open.creat"
        open_file file_a, #O_WRONLY | O_CREAT | O_EXCL
        expect  low=3, high=15
        sta     fd_a

        needs   "open.creat"

        test    "write.xstack"
        xstack_push head, #A_XSTACK
        write_xstack fd_a
        expect  value=A_XSTACK

        test    "write.xram"
        write_xram #payload + A_XSTACK, #A_XRAM, fd_a
        expect  value=A_XRAM

        test    "lseek.tell"
        f_lseek #0, #SEEK_CUR, fd_a
        expect  value=A_SIZE

        test    "sync.fd"
        syncfs  fd_a
        expect

        test    "stat.synced"
        stat_of file_a
        expect  at=entry.fsize, value=A_SIZE

        test    "close.fd"
        close_file fd_a
        expect

        test    "close.again"
        close_file fd_a
        expect  fails=EBADF

        test    "open.excl"
        open_file file_a, #O_WRONLY | O_CREAT | O_EXCL
        expect  fails=EEXIST

        test    "open.dir"
        open_file base, #O_RDONLY
        expect  fails=EACCES

        test    "open.rd"
        open_file file_a, #O_RDONLY
        expect  low=3, high=15
        sta     fd_a

        needs   "open.rd"

        test    "write.rdonly"
        xstack_push "Z"
        write_xstack fd_a
        expect  fails=EBADF

        test    "read.xstack"
        read_xstack #A_XSTACK, fd_a
        expect  value=A_XSTACK
        xstack_pop got
        expect_same got, head, A_XSTACK

        test    "read.xram"
        read_xram #copied, #A_XRAM, fd_a
        expect  value=A_XRAM
        expect_same_xram copied, payload + A_XSTACK, A_XRAM

        test    "read.eof"
        read_xstack #16, fd_a
        expect  value=0

        test    "read.count"
        read_xstack #513, fd_a
        expect  fails=EINVAL

        needs

        test    "read.badfd"
        read_xstack #16, #15
        expect  fails=EBADF

        test    "isatty.file", needs="open.rd"
        isatty  fd_a
        expect  value=0

        test    "isatty.stdout"
        isatty  #STDOUT
        expect  value=1

; ---- Seeks

        needs   "open.rd"

        test    "lseek.set"
        f_lseek #100, #SEEK_SET, fd_a
        expect  value=100
        read_xstack #8, fd_a
        expect  value=8
        xstack_pop got
        expect_same got, head + 100, 8

        test    "lseek.cur"
        f_lseek #-50, #SEEK_CUR, fd_a
        expect  value=58

        test    "lseek.end"
        f_lseek #-4, #SEEK_END, fd_a
        expect  value=A_SIZE - 4

        test    "lseek.cc65"
        f_lseek_cc65 #10, #SEEK_SET, fd_a
        expect  value=10

        test    "lseek.cc65cur"
        f_lseek_cc65 #-2, #SEEK_CUR, fd_a
        expect  value=8

        test    "lseek.cc65end"
        f_lseek_cc65 #-4, #SEEK_END, fd_a
        expect  value=A_SIZE - 4

        test    "lseek.whence"
        f_lseek #0, #7, fd_a
        expect  fails=EINVAL

        test    "lseek.neg"
        f_lseek #-1, #SEEK_SET, fd_a
        expect  fails=EINVAL

        test    "lseek.rdclamp"         ; the end is as far as a reader can go
        f_lseek #99999, #SEEK_SET, fd_a
        expect  value=A_SIZE

        section

        test    "lseek.gap", needs="open.creat" ; a writer leaves zeros behind it
        open_file file_b, #O_WRONLY | O_CREAT | O_TRUNC
        expect  low=3, high=15
        sta     fd_b
        f_lseek #GAP, #SEEK_SET, fd_b
        expect  value=GAP
        xstack_push head, #16
        write_xstack fd_b
        expect  value=16
        close_file fd_b
        open_file file_b, #O_RDONLY
        expect  low=3, high=15
        sta     fd_b
        stz     rounds
@part:  read_xstack #GAP // 4, fd_b
        expect  value=GAP // 4
        ldx     #GAP // 4
:       lda     RIA_XSTACK
        bne     :+
        dex
        bne     :-
:       expect_equal
        inc     rounds
        lda     rounds
        cmp     #4
        jne     @part
        read_xstack #32, fd_b
        expect  value=16
        xstack_pop got
        expect_same got, head, 16

        test    "lseek.con"
        open_file "CON:", #O_RDWR
        expect  low=3, high=15
        sta     fd_x
        f_lseek #0, #SEEK_CUR, fd_x
        expect  fails=ESPIPE

; ---- How a file is opened

        section
        needs   "open.creat"

        test    "open.append"
        open_file file_a, #O_WRONLY | O_APPEND
        expect  low=3, high=15
        sta     fd_a
        xstack_push head, #16
        write_xstack fd_a
        expect  value=16
        f_lseek #0, #SEEK_CUR, fd_a
        expect  value=A_SIZE + 16

        section
        needs   "open.creat"

        test    "open.trunc"
        open_file file_a, #O_WRONLY | O_TRUNC
        expect  low=3, high=15
        sta     fd_a
        f_lseek #0, #SEEK_END, fd_a
        expect  value=0

        section
        needs   "open.creat"

        test    "open.rdwr"
        open_file file_a, #O_RDWR
        expect  low=3, high=15
        sta     fd_a
        xstack_push head, #RDWR
        write_xstack fd_a
        expect  value=RDWR
        f_lseek #0, #SEEK_SET, fd_a
        expect  value=0
        read_xstack #RDWR, fd_a
        expect  value=RDWR
        xstack_pop got
        expect_same got, head, RDWR

        section
        needs   "open.creat"

        test    "open.reopen"
        open_file file_a, #O_RDONLY
        expect  low=3, high=15
        sta     fd_a
        f_lseek #0, #SEEK_END, fd_a
        expect  value=RDWR
        f_lseek #0, #SEEK_SET, fd_a
        expect  value=0
        read_xstack #RDWR + 1, fd_a
        expect  value=RDWR
        xstack_pop got
        expect_same got, head, RDWR

; ---- Descriptors

        section
        needs   "open.rdwr"

        test    "dup.ok"
        open_file file_a, #O_RDONLY
        expect  low=3, high=15
        sta     fd_a
        dup     fd_a
        expect  low=3, high=15
        sta     fd_b
        dec                             ; the lowest free one, right after fd_a
        cmp     fd_a
        expect_equal

        test    "dup.shared", needs="dup.ok"
        read_xstack #8, fd_a
        expect  value=8
        xstack_drop
        f_lseek #0, #SEEK_CUR, fd_b
        expect  value=8

        test    "dup2.ok", needs="dup.ok"
        dup2    fd_a, #14
        expect  value=14

        test    "dup2.same", needs="dup.ok"
        dup2    fd_a, fd_a
        expect
        cmp     fd_a
        expect_equal

        test    "dup2.range", needs="dup.ok"
        dup2    fd_a, #16
        expect  fails=EBADF

        test    "dup.close", needs="dup.shared"
        close_file fd_a
        expect
        read_xstack #8, fd_b
        expect  value=8
        xstack_pop got
        expect_same got, head + 8, 8
        close_file fd_b
        expect
        read_xstack #8, #14             ; dup2.ok's shares the file and its place too
        expect  value=8
        xstack_pop got
        expect_same got, head + 16, 8
        close_file #14
        expect

        section
        needs   "open.rdwr"

        test    "limit.files"           ; eight files can be open at once
        stz     rounds
:       open_file file_a, #O_RDONLY
        expect  low=3, high=15
        inc     rounds
        lda     rounds
        cmp     #8
        jne     :-
        open_file file_a, #O_RDONLY
        expect  fails=EMFILE

        section

        test    "limit.fds"             ; and 16 descriptors, with those of the console
        open_file "CON:", #O_RDWR
        expect  low=3, high=15
        sta     fd_x
:       dup     fd_x
        bmi     :+
        sta     last
        bra     :-
:       expect  fails=EMFILE
        lda     last
        cmp     #15
        expect_equal

; ---- Two files

        section
        needs   "open.rdwr"

        test    "copy.open"
        open_file file_a, #O_WRONLY | O_TRUNC
        expect  low=3, high=15
        sta     fd_a
        write_xram #payload, #COPY, fd_a
        expect  value=COPY
        close_file fd_a
        open_file file_a, #O_RDONLY
        expect  low=3, high=15
        sta     fd_a
        open_file file_b, #O_WRONLY | O_CREAT | O_TRUNC
        expect  low=3, high=15
        sta     fd_b

        test    "copy.run", needs="copy.open"
        stz     place
        stz     place+1
@block: read_xram #copied, #BLOCK, fd_a
        expect  value=BLOCK
        write_xram #copied, #BLOCK, fd_b
        expect  value=BLOCK
        lda     place+1
        clc
        adc     #>BLOCK
        sta     place+1
.for fd in (fd_a, fd_b)
        f_lseek #0, #SEEK_CUR, fd
        expect
        cpx     place+1
        expect_equal
.end
        lda     place+1
        cmp     #>COPY
        jne     @block
        read_xram #copied, #BLOCK, fd_a
        expect  value=0

        test    "copy.close", needs="copy.open"
        close_file fd_a
        expect
        close_file fd_b
        expect

        test    "copy.compare", needs="copy.close"
        open_file file_b, #O_RDONLY
        expect  low=3, high=15
        sta     fd_b
        read_xram #copied, #COPY, fd_b
        expect  value=COPY
        expect_same_xram copied, payload, COPY
        read_xram #copied, #1, fd_b
        expect  value=0

; Two descriptors that write one file would each keep its own end.
.for name, mode in (("open.writers", open_file.O_WRONLY), ("open.readers", open_file.O_RDONLY))
        section
        needs   "open.rdwr"
        test    name
        open_file file_a, #O_WRONLY
        expect  low=3, high=15
        open_file file_a, #mode
        expect  fails=EBUSY
.end

; ---- Sync

        section

        test    "sync.badfd"
        syncfs  #15
        expect  fails=EBADF

        test    "sync.con"
        open_file "CON:", #O_RDWR
        expect  low=3, high=15
        sta     fd_x
        syncfs  fd_x
        expect

; ---- Attributes and dates

        section
        needs   "copy.compare"

        test    "stat.file"
        stat_of file_a
        expect  at=entry.fsize, value=COPY
        expect_bits AM_ARC | AM_DIR, value=AM_ARC
        expect_same entry.fname, name_a, len(FILE_A) + 1

        test    "stat.dir"
        stat_of base
        expect_bits AM_DIR, value=AM_DIR
        expect_same entry.fname, name_base, len(BASE) + 1

        test    "chmod.rdo"
        f_chmod file_a, #AM_RDO, #AM_RDO
        expect
        stat_of file_a
        expect  at=entry.fattrib, size=1, value=AM_ARC | AM_RDO, digits=2

        test    "rdo.open", needs="chmod.rdo"
        open_file file_a, #O_WRONLY
        expect  fails=EACCES

        test    "rdo.remove", needs="chmod.rdo"
        remove  file_a
        expect  fails=EACCES

        test    "chmod.hid"
        f_chmod file_a, #AM_HID, #AM_HID
        expect
        stat_of file_a
        expect  at=entry.fattrib, size=1, value=AM_ARC | AM_RDO | AM_HID, digits=2

        test    "chmod.dirbit"          ; a directory stays one
        f_chmod base, #0, #AM_DIR
        expect
        stat_of base
        expect_bits AM_DIR, value=AM_DIR

        test    "chmod.clear"
        f_chmod file_a, #0, #AM_RDO | AM_HID | AM_SYS
        expect
        stat_of file_a
        expect  at=entry.fattrib, size=1, value=AM_ARC, digits=2

; The value has the time in its high half and the date in its low one.
        test    "utime.mtime"
        f_utime file_a, #MDATE, #MTIME, #0, #0
        expect
        stat_of file_a
        expect  at=entry.fdate, value=MTIME << 16 | MDATE, digits=8

        test    "utime.crtime"
        f_utime file_a, #0, #0, #CRDATE, #CRTIME
        expect
        stat_of file_a
        expect  at=entry.crdate, value=CRTIME << 16 | CRDATE, digits=8

        test    "utime.keep", needs="utime.mtime"
        f_utime file_a, #0, #0, #0, #0
        expect
        stat_of file_a
        expect  at=entry.fdate, value=MTIME << 16 | MDATE, digits=8

        test    "chmod.missing"
        path_of path, base, "NOPE"
        f_chmod path, #AM_RDO, #AM_RDO
        expect  fails=ENOENT

; ---- Renames and removals

        test    "mkdir.sub"
        f_mkdir sub
        expect

        test    "rename.ok"
        rename  file_a, file_c
        expect
        f_stat  file_a
        expect  fails=ENOENT
        f_stat  file_c
        expect

        test    "rename.missing"
        path_of path, base, "NOPE"
        rename  path, file_a
        expect  fails=ENOENT

        test    "rename.replace", needs="rename.ok"
        write_ten file_c                ; shorter than B, so the size says which it is
        rename  file_c, file_b
        expect
        f_stat  file_c
        expect  fails=ENOENT
        stat_of file_b
        expect  at=entry.fsize, value=10

        test    "rename.ontodir", needs="mkdir.sub"
        rename  file_b, sub
        expect  fails=EACCES

        test    "rename.xdrive"
        rename  file_b, "ROM:x"
        expect  fails=ENODEV

        test    "rename.empty"
        rename  file_b, ""
        expect  fails=ENOENT

        test    "remove.file"
        remove  file_b
        expect
        f_stat  file_b
        expect  fails=ENOENT

        test    "remove.missing"
        remove  file_b
        expect  fails=ENOENT

; ---- Directories

        section
        needs   "mkdir.sub"

        test    "dir.fill"
        write_ten file_a
        write_ten file_d

        test    "opendir.ok"
        f_opendir base
        expect  low=0, high=7
        sta     des

        needs   "opendir.ok"

        test    "readdir.all"           ; TEMP1.TMP and TEMPDIR, in any order
        read_entry
        sta     first
        read_entry
        sta     second
        ora     first
        cmp     #1 | 2
        expect_equal
        read_entry
        cmp     #0
        expect_equal

        test    "telldir.end", needs="readdir.all"
        f_telldir des
        expect  value=2

        test    "seekdir.ok", needs="readdir.all" ; back from the end, past one entry
        f_seekdir #1, des
        expect
        read_entry
        cmp     second
        expect_equal

        test    "rewinddir", needs="readdir.all"
        f_rewinddir des
        expect
        read_entry
        cmp     first
        expect_equal

        test    "seekdir.range"
        f_seekdir #99, des
        expect  fails=EINVAL

        test    "closedir.ok"
        f_closedir des
        expect

        test    "closedir.again"
        f_closedir des
        expect  fails=EBADF

        needs

        test    "opendir.missing"
        path_of path, base, "NOPE"
        f_opendir path
        expect  fails=ENOENT

        test    "opendir.rom"
        f_opendir "ROM:"
        expect  fails=ENODEV

        test    "limit.dirs", needs="opendir.ok" ; eight can be open at once
        stz     rounds
:       f_opendir base
        expect  low=0, high=7
        inc     rounds
        lda     rounds
        cmp     #8
        jne     :-
        f_opendir base
        expect  fails=EMFILE

        section

        test    "rmdir.notempty", needs="dir.fill"
        remove  sub
        expect  fails=EEXIST

        test    "rmdir.ok", needs="dir.fill"
        remove  file_d
        expect
        remove  sub
        expect

; ---- The drive

        test    "getfree.ok"
        f_getfree drive
        expect
        xstack_pop got, #8
        expect  at=got+4, low=1, high=$FFFFFFFF
        sec                             ; the free blocks are no more than all
.for i in range(4)
        lda     got+4+i
        sbc     got+i
.end
        lda     #0
        rol
        cmp     #1
        expect_equal

        test    "getlabel.ok"
        f_getlabel drive
        expect  low=0, high=11
        sta     label_length
        xstack_pop label_old, #16

        test    "getlabel.path"
        join    path, drive, "x"
        f_getlabel path
        expect  fails=EINVAL

; SAVE: is the ROM's own, so its label changes and comes back. A user's drive is
; never renamed: there the label is only read again, and must be the same.
        test    "setlabel.ok", needs="getlabel.ok"
        lda     is_save
        jeq     @read
        join    path, drive, LABEL
        f_setlabel path
        expect
        f_getlabel drive
        expect  value=len(LABEL)
        xstack_pop label_new, #16
        expect_same label_new, label_test, len(LABEL) + 1
        join    path, drive, label_old
        f_setlabel path
        expect
@read:  f_getlabel drive
        expect
        cmp     label_length
        expect_equal
        xstack_pop label_new, #16
        expect_same_text label_new, label_old

        test    "setlabel.nodrive"
        f_setlabel "NODRIVE"
        expect  fails=EINVAL

; ---- Devices

        section

        test    "con.open"
        open_file "CON:", #O_RDWR
        expect  low=3, high=15
        sta     fd_x
        isatty  fd_x
        expect  value=1

        test    "tty.open"
        open_file "TTY:", #O_RDWR
        expect  low=3, high=15

        section

        test    "rom.read"
        open_file "ROM:payload", #O_RDONLY
        expect  low=3, high=15
        sta     fd_x
        read_xram #copied, #ROM_READ, fd_x
        expect  value=ROM_READ
        expect_same_xram copied, payload, ROM_READ

        test    "rom.write"
        open_file "ROM:payload", #O_WRONLY
        expect  fails=EACCES

        test    "rom.missing"
        open_file "ROM:nope", #O_RDONLY
        expect  fails=ENOENT

        test    "rom.stat"
        f_stat  "ROM:"
        expect  fails=ENODEV

; ---- Starting another ROM
;
; None of these may start anything. exec.busy is refused twice over, by the open
; ROM: file and by its path. The others run with nothing open, because EBUSY
; comes before EACCES. exec.save is refused by its path, and exec.cwdsave by
; SAVE: being the current drive, though its path is the ROM's own.

        test    "exec.busy", needs="rom.read"
        exec_of "ROM:payload"
        expect  fails=EBUSY

        section

        test    "exec.save"
        exec_of "SAVE:TEMPTEST.RP6502"
        expect  fails=EACCES

        test    "chdir.save"            ; by the number of an old operation
        chdrive "SAVE:"
        expect

        test    "exec.cwdsave", needs="chdir.save"
        clc
        lda     args
        adc     #<args
        sta     source
        lda     args+1
        adc     #>args
        sta     source+1
        exec_of (source)
        expect  fails=EACCES

        section
        chdir   cwd_start

; ---- And all of it goes

        test    "clean.files"           ; each is tried, whatever the others do
        stz     clean_errno
.for name in (file_a, file_b, file_c)
        f_chmod name, #0, #AM_RDO
.end
.for name in (file_d, sub, file_a, file_b, file_c)
        remove  name
        bpl     :+
        lda     RIA_ERRNO
        cmp     #ENOENT
        beq     :+
        ldx     clean_errno
        bne     :+
        sta     clean_errno
:
.end
        lda     clean_errno
        cmp     #0
        expect_equal

        test    "clean.base"
        remove  base
        expect

        test    "clean.gone"
        f_stat  base
        expect  fails=ENOENT

        test    "clean.cwd"
        getcwd
        expect
        xstack_pop cwd, #256
        expect_same_text cwd, cwd_start

        end_test
        jsr     tests_done
        lda     fails
        beq     :+
        lda     #1
        sta     failed
:       rts

; What the entry is, in A: 1 for TEMP1.TMP, 2 for TEMPDIR, 0 at the end of the
; directory, and 4 for any other.
entry_kind:
        lda     entry.fname
        beq     @end
        point   source, entry.fname
        point   into, name_a
        jsr     same_text
        bne     :+
        lda     entry.fattrib
        and     #AM_DIR
        bne     @other
        lda     #1
        rts
:       point   into, name_sub
        jsr     same_text
        bne     @other
        lda     entry.fattrib
        and     #AM_DIR
        beq     @other
        lda     #2
        rts
@other: lda     #4
@end:   rts

; What run.py reads.
def names():
    return tests

import os, sys

; ctest runs these in a directory of their own, and gives the emulator's
; --save-file in the arguments.
def run_on(drive, rom):
    import run
    assert run.main(["emu", "--rom", rom, "--drive", drive, "--work", os.getcwd(), "--", *sys.argv[1:]]) == 0

def test_filetest_save(rom):
    """The whole file API on SAVE:, the .sav that ctest gives the run."""
    run_on("SAVE:", rom)

def test_filetest_fs(rom):
    """The whole file API on the host's own drive, in the test's directory."""
    run_on("host", rom)
