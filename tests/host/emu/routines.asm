; Routines that the test calls one at a time, in the program and in an overlay.

.include "rp6asm.inc"

.region level, at=$4000, max=$5000
.overlay castle, in=level, holds=CASTLE
.overlay cave, in=level, holds=CAVE
castle_copy: .byte castle
cave_copy:   .byte cave

.segment ZEROPAGE, at=$10, bss
turns:  .bss 2
deep:   .bss 1
goes:   .bss 1

.segment CASTLE
draw:   ldx #100                ; 100 turns
@more:  dex
        bne @more
        rts
        .byte "the walls of the castle are thick and cold"

.segment CAVE
hum:    ldx #10
@more:  nop
        dex
        bne @more
        rts
        .byte "the bats of the cave are asleep at this hour"

.segment CODE, at=$0200
start:  stz turns
        stz turns+1
        stz goes
        lda #$5A
        ldx #$A5
        ldy #$3C
main:   inc turns               ; the test stops here, and nothing else changes A, X and Y
second: bne main
        inc turns+1
        bbr0 goes,main
        stz goes
        jsr both
        bra main

twice:  asl                     ; A is A * 2, and X what was in Y
        pha
        phy
        plx
        pla
        rts

.macro bring what
        ldx #0
:       lda what,x
        sta $4000,x
        inx
        cpx #48
        bne :-
.end
to_castle:
        bring castle_copy
        rts
to_cave:
        bring cave_copy
        rts

both:   jsr to_castle
        jsr draw
        jsr to_cave
        jsr hum
        rts

recurse:                        ; A levels deep
        inc deep
        dec
        beq :+
        jsr recurse
:       rts

small:  xreg    1, 0, 0, 2      ; a canvas of 320 x 180
        rts

def test_canvas_size(emu):
    emu("""
        wait at main
        expect canvas.width == 640 and canvas.height == 480
        call small
        wait canvas.width == 320 2
        expect canvas.height == 180
    """)

def test_routines(emu):
    emu("""
        wait at main
        call twice 21 1 9
        expect cpu.a == 42 and cpu.x == 9 and cpu.y == 9
        call twice cpu.a
        expect cpu.a == 84
        # The program goes on with the registers that it had.
        wait at main
        expect cpu.a == $5A and cpu.x == $A5 and cpu.y == $3C
        run 1
        call twice 1
        expect cpu.a == 2
        wait at main
        expect cpu.a == $5A and cpu.x == $A5 and cpu.y == $3C
        poke uint8(deep) 0
        call recurse 7
        expect uint8(deep) == 7
    """)

; catches: a savestate made after call that has the routine's registers.
def test_state_after_call(emu):
    emu("""
        wait at main
        call twice 21 1 9
        state save "called.sta"
        call twice 3
        state load "called.sta"
        wait at main
        expect cpu.a == $5A and cpu.x == $A5 and cpu.y == $3C
    """)

; catches: a routine that returns to where the machine before stood.
def test_call_in_another_machine(emu):
    rom = emu.status()["ROM"]
    emu(f"""
        wait at main
        state save "main.sta"
        wait at second
        state load "main.sta"
        expect cpu.pc == main
        call twice 3
        expect cpu.a == 6 and cpu.pc == main
        sys stop
        sys run
        call twice 3
        expect cpu.a == 6
        wait at main
        sys stop
        load "{rom}"
        call twice 3
        expect cpu.a == 6
    """)

; catches: counts of the program before kept under the overlays of the next one.
def test_profile_of_the_next_program(emu):
    rom = emu.status()["ROM"]
    emu(f"""
        wait at main
        profile start
        call to_castle
        sys stop
        load "{rom}"
        wait at main
    """)
    rows = emu.profile()
    assert not [row for row in rows if row.function == "to_castle"], rows
    assert [row.runs for row in rows if row.function == "start"][0] == 1, rows

; catches: the cycles of one overlay counted for the other at its address.
def test_profile(emu):
    emu("""
        wait at main
        call to_castle
        profile start
        call draw
        call draw
        call to_cave
        call hum
        call to_castle
        call draw
    """)
    rows = emu.profile()
    cycles, runs = {}, {}
    for row in rows:
        cycles[row.overlay, row.function] = cycles.get((row.overlay, row.function), 0) + row.cycles
        runs[row.line] = row.runs
    # ldx, a hundred turns of dex and bne, and rts; and with a nop, ten.
    assert cycles["castle", "draw"] == 3 * (2 + 100 * 5 - 1 + 6), cycles
    assert cycles["cave", "hum"] == 2 + 10 * 7 - 1 + 6, cycles
    branch = [row for row in rows if row.overlay == "castle" and row.taken is not None]
    assert [(row.runs, row.taken) for row in branch] == [(300, 297)], branch
    assert branch[0].line.endswith("routines.asm:19"), branch

; catches: what an overlay runs before its first byte that is not in the other one,
; counted for the other one.
def test_profile_of_a_swap(emu):
    def runs(rows):
        return {(row.overlay, row.function): row.runs for row in rows if row.address == 0x4000}
    each_once = {("castle", "draw"): 1, ("cave", "hum"): 1}
    emu("wait at main\nprofile start\ncall both")
    assert runs(emu.profile()) == each_once
    # A swap that neither the profiler nor the debugger saw.
    emu("""
        profile start
        call to_castle
        call draw
        profile stop
        poke uint8(goes) 1
        run 5
        profile start
        call $4000
    """)
    assert runs(emu.profile()) == {("cave", "hum"): 1}
    # One that a script made.
    castle = emu.bytes("castle_copy", 48)
    emu("profile start\ncall hum")
    emu("poke uint8($4000) " + " ".join(map(str, castle)))
    emu("call $4000")
    assert runs(emu.profile()) == each_once

def test_memories(emu):
    emu("wait at main\ncall to_castle")
    assert emu.castle.uint8("draw") == 0xA2 and emu.uint8("draw + 1") == 100
    assert emu.bytes("draw", 2) == b"\xA2\x64" and emu.uint16(0x4000) == 0x64A2
    assert emu.value("address(draw) + 1") == 0x4001
