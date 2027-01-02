; Routines that the test calls one at a time, in the program and in an overlay.

.include "rp6asm.inc"
import json, rp6502, types

.region level, at=$4000, max=$5000
.overlay castle, in=level
.segment CASTLE
.end
.overlay cave, in=level
.segment CAVE
.end
castle_copy: .byte castle.data
cave_copy:   .byte cave.data

.segment ZEROPAGE, at=$10
turns:  .res uint16
deep:   .res uint8
goes:   .res uint8

.in castle.CASTLE
draw:   ldx #100                ; 100 turns
@more:  dex
        bne @more
        rts
bricks: .int16 5, 6
words:  .byte "the walls of the castle are thick and "
.end

.in cave.CAVE
hum:    ldx #10
@more:  nop
        dex
        bne @more
        rts
        .byte "the bats of the cave are asleep at this hour"
.end

.xram
.segment MOTE, at=$C400
mote:   .res 2                  ; the program writes it through RIA_RW0
.end

.segment CODE, at=$0200
reset:  stz turns
        stz turns+1
        stz goes
        lda #<mote
        sta RIA_ADDR0
        lda #>mote
        sta RIA_ADDR0+1
        stz RIA_STEP0
        lda #$5A
        ldx #$A5
        ldy #$3C
main:   inc turns               ; the test stops here, and nothing else changes A, X and Y
second: bne main
        inc turns+1
        stz RIA_RW0             ; mote, every 256 turns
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

forever:
        pha
        ldx #0
        bra forever

recurse:                        ; A levels deep
        inc deep
        dec
        beq :+
        jsr recurse
:       rts

small:  xreg    1, 0, 0, 2      ; a canvas of 320 x 180
        rts

cold:   .int16 -5
steps:  .int8 -1, 0, 127
depth:  .int24 -100000
debt:   .int64 -2
stars:  .uint64 $FFFFFFFFFFFFFFFF
bare:   .word $FFFB
pair:   .word 1, 2

.struct Ball
x:      .res int16
y:      .res 2
spin:   .res int8 * 2
.end
.struct Status
pc:     .res uint8
pad:    .res uint8
.end
.segment VACANT, at=$3F00       ; nothing is in it
.segment ROOM
ball:   .res Ball
balls:  .res Ball * 3
one:    .res Ball * 1
none:   .res int8 * 0
mouse:  .res uint8
gamepad: .res Ball * 3
status: .res Status

def test_canvas_size(emu):
    """A screenshot has the size of the canvas."""
    def size():
        emu('screenshot "canvas.png"')
        with open("canvas.png", "rb") as f:
            png = f.read(24)
        return [int.from_bytes(png[at : at + 4], "big") for at in (16, 20)]
    emu("run to main")
    assert size() == [640, 480]
    emu("call small\nrun 2")
    assert size() == [320, 180]

def test_routines(emu):
    emu("""
        run to main
        call twice 21 1 9
        expect status.a == 42 and status.x == 9 and status.y == 9
        call twice status.a
        expect status.a == 84
        # The program goes on with the registers that it had.
        run to main
        expect status.a == $5A and status.x == $A5 and status.y == $3C
        run 1
        call twice 1
        expect status.a == 2
        run to main
        expect status.a == $5A and status.x == $A5 and status.y == $3C
        uint8(deep) = 0
        call recurse 7
        expect uint8(deep) == 7
    """)

; catches: a call that times out and leaves its registers, its stack or its place behind.
def test_call_that_does_not_return(emu):
    for routine in "main", "forever":
        before = emu("run to main\nstatus")
        try:
            emu(f"call {routine} 1 2 3")
        except rp6502.ScriptError as e:
            assert e.reason.startswith(f"call {routine} 1 2 3 timed out after 600 frames at $"), e
        else:
            raise AssertionError("it returned")
        assert emu("status") == before
        emu("run to main\nexpect status.a == $5A and status.x == $A5 and status.y == $3C and status.sp == %d" % before["sp"])

; catches: a register that is set in the middle of an instruction, or lost after a call.
def test_registers_of_the_6502(emu):
    emu("""
        run 1
        status.pc = reset
        expect status.pc == reset
        run to main
        status.a = 1
        status.x = 2
        status.y += 3
        expect status.pc == main
        run to second
        expect status.a == 1 and status.x == 2 and status.y == $3F
        call twice 5
        status.x = 7
        status.sp -= 1
        status.p |= 8
        run to main
        expect status.a == 1 and status.x == 7 and status.sp == $FC and status.p & 8
    """)
    for turn in range(20):
        emu("run 1\nstatus.a = 77\nexpect status.a == 77\nrun to main\nexpect status.a == 77")

; catches: a savestate made after call that has the routine's registers.
def test_state_after_call(emu):
    emu("""
        run to main
        call twice 21 1 9
        state save "called.sta"
        call twice 3
        state load "called.sta"
        run to main
        expect status.a == $5A and status.x == $A5 and status.y == $3C
    """)

; catches: a routine that returns to where the machine before stood.
def test_call_in_another_machine(emu):
    rom = emu("status.rom")
    emu(f"""
        run to main
        state save "main.sta"
        run to second
        state load "main.sta"
        expect status.pc == main
        call twice 3
        expect status.a == 6 and status.pc == main
        stop
        start
        call twice 3
        expect status.a == 6
        run to main
        stop
        load "{rom}"
        call twice 3
        expect status.a == 6
    """)

def profile(emu):
    """The rows of a profile, with their fields as attributes."""
    emu('profile stop "profile.json"')
    with open("profile.json", encoding="utf-8") as f:
        return [types.SimpleNamespace(**row) for row in json.load(f)]

; catches: counts of the program before kept under the overlays of the next one.
def test_profile_of_the_next_program(emu):
    rom = emu("status.rom")
    emu(f"""
        run to main
        profile start
        call to_castle
        stop
        load "{rom}"
        run to main
    """)
    rows = profile(emu)
    assert not [row for row in rows if row.function == "to_castle"], rows
    assert [row.runs for row in rows if row.function == "reset"][0] == 1, rows

; catches: the cycles of one overlay counted for the other at its address.
def test_profile(emu):
    emu("""
        run to main
        call to_castle
        profile start
        call draw
        call draw
        call to_cave
        call hum
        call to_castle
        call draw
    """)
    rows = profile(emu)
    cycles, runs = {}, {}
    for row in rows:
        cycles[row.overlay, row.function] = cycles.get((row.overlay, row.function), 0) + row.cycles
        runs[row.line] = row.runs
    # ldx, a hundred turns of dex and bne, and rts; and with a nop, ten.
    assert cycles["castle", "draw"] == 3 * (2 + 100 * 5 - 1 + 6), cycles
    assert cycles["cave", "hum"] == 2 + 10 * 7 - 1 + 6, cycles
    branch = [row for row in rows if row.overlay == "castle" and row.taken is not None]
    assert [(row.runs, row.taken) for row in branch] == [(300, 297)], branch
    assert branch[0].line.endswith("routines.asm:24"), branch

; catches: what an overlay runs before its first byte that is not in the other one,
; counted for the other one.
def test_profile_of_a_swap(emu):
    def runs(rows):
        return {(row.overlay, row.function): row.runs for row in rows if row.address == 0x4000}
    each_once = {("castle", "draw"): 1, ("cave", "hum"): 1}
    emu("run to main\nprofile start\ncall both")
    assert runs(profile(emu)) == each_once
    # A swap that neither the profiler nor the debugger saw.
    emu("""
        profile start
        call to_castle
        call draw
        profile stop "unused.json"
        uint8(goes) = 1
        run 5
        profile start
        call $4000
    """)
    assert runs(profile(emu)) == {("cave", "hum"): 1}
    # One that a script made.
    castle = emu("uint8(castle_copy, 48)")
    emu(f"profile start\ncall hum\nuint8($4000) = {castle}\ncall $4000")
    assert runs(profile(emu)) == each_once

; catches: a number of assembly without its sign or without its type, and a type or elements made up for what has only a size;
; a place in the code without the size that the assembler gives it.
def test_types(emu):
    emu("run to main\nint16(ball) = -3\nuint16(ball.y) = 7\nint8(ball.spin) = [-128, 1]")
    for name, kind, value in [
        ("cold", "int16", -5), ("steps", "int8[3]", [-1, 0, 127]), ("depth", "int24", -100000), ("debt", "int64", -2),
        ("stars", "uint64", 2**64 - 1), ("turns", "uint16", emu("uint16(turns)")), ("ball.x", "int16", -3),
        ("ball.spin", "int8[2]", [-128, 1]), ("ball", "Ball", {"x": -3, "y": None, "spin": [-128, 1]}),
        ("steps[2]", "int8", 127), ("ball.spin[0]", "int8", -128), ("balls[1]", "Ball", emu("val(balls[1])")),
    ]:
        got = emu(name)
        want = {"addr": emu(f"{name} + 0"), "size": emu(f"size({name})"), "type": kind, "val": value, "overlay": None}
        assert got == want and list(got) == list(want), got
        assert [emu(f"{part}({name})") for part in want] == list(want.values()), got
    for name, size in ("bare", 2), ("pair", 4), ("ball.y", 2):
        got = emu(name)
        assert got == {"addr": emu(f"{name} + 0"), "size": size, "type": None, "val": None, "overlay": None}, got
    assert emu("type(balls)") == "Ball[3]" and emu("size(balls)") == 18 and emu("[len(balls), len(ball.spin)]") == [3, 2]
    assert emu("[size(forever), size(recurse), size(small), size(CODE) > 99]") == [5, 9, 13, True]
    # An array of one element, and one of none.
    assert emu("[len(one), len(none), size(none)]") == [1, 0, 0] and emu("type(one)") == "Ball[1]" and emu("type(none)") == "int8[0]"
    assert emu("val(one[0].x) = 3\nval(one)") == [emu("val(one[0])")] and emu("val(none)") == [] and emu("val(one[0].x)") == 3
    assert emu("[balls[-1].spin[-1] - balls, val(steps[-1]), val(steps[-3]), one[-1] - one]") == [17, 127, -1, 0]
    # An array that has a name of the machine's.
    assert emu("[len(gamepad), size(gamepad), len(gamepad[-1].spin), len([gamepad[0].left]), len(stdout) == len(stdout[:])]") == [3, 18, 2, 1, True]
    assert emu("balls[2].spin[1] - balls") == 17
    emu("""
        val(balls[2].x) = -7
        val(balls[2].x) += 1
        expect val(balls[uint8(pair + 2)].x) == -6 == int16(balls + 12)
        val(balls[1].spin) = [4, 6]
        val(balls[1].spin) = [5]
        expect val(balls[1].spin) == [5, 6]
        val(steps) = [7, -8]
        expect val(steps) == [7, -8, 127] and val(steps)[-1] == 127
        val(stars) = $FFFFFFFFFFFFFFFF
        val(debt) = -(2 ** 63)
        expect val(stars) == 18446744073709551615 and val(debt) == -9223372036854775808
        # A variable with the name of a part of the machine.
        val(mouse) = 200
        mouse.left = 1
        expect val(mouse) == 200 == uint8(mouse) and mouse.x == 0 and uint8(mouse + 0) == 200
        expect addr(mouse) != 0 and mouse.left
        val(status.pad) = 7
        expect addr(status.pad) == addr(status) + 1 and val(status) == val(status) and val(status).pad == 7 and status.pc == main
    """)
    for line, why in [
        ("val(steps) = [1, 2, 3, 4]", "expected at most 3 elements, got 4"), ("val(steps) = [1, 200]", "int8 must be in range(-128, 128), not 200"),
        ("val(ball) = 1", "cannot assign to a whole struct: 'ball'"), ("val(balls) = [1]", "cannot assign to a whole struct: 'balls'"),
        ("val(turns) = -1", "uint16 must be in range(0, 65536), not -1"), ("val(bare)", "'bare' has no type"),
        ("steps[3]", "list index out of range"), ("cold[0]", "'cold' is not an array"),
        ("pair[1]", "'pair' is not an array"), ("len(pair)", "object of type 'int' has no len()"), ("ball.y[0]", "'ball.y' is not an array"),
        ("val(steps) += 1", "unsupported operand type(s) for +: 'list' and 'int'"), ("mouse", None), ("len(mouse)", "object of type 'dict' has no len()"),
        ("steps[-4]", "list index out of range"), ("one[1]", "list index out of range"), ("none[0]", "list index out of range"),
    ]:
        try:
            got = emu(line)
            assert why is None and got == {"left": True}, (line, got)
        except rp6502.ScriptError as e:
            assert e.reason == why, (line, e.reason)
    assert emu("val(steps)") == [7, -8, 127]

; catches: a part of the memory map that is taken for another one, or for a variable.
def test_parts_of_the_memory_map(emu):
    emu("run to main\ncall to_castle")
    for name, kind, overlay in [
        ("level", "region", None), ("castle", "overlay", "castle"), ("cave", "overlay", "cave"), ("castle.CASTLE", "segment", "castle"),
        ("CAVE", "segment", "cave"), ("CODE", "segment", None), ("VACANT", "segment", None), ("MOTE", "segment", None),
        ("CODE.end", None, None),
    ]:
        want = {"addr": emu(f"{name} + 0"), "size": emu(f"size({name})"), "type": kind, "val": None, "overlay": overlay}
        assert emu(name) == (want if name != "MOTE" else {**want, "memory": "xram"}) and emu(f"type({name})") == kind, emu(name)
        assert kind is None or emu(f"val({name})") is None
    for line, why in ("val(CODE) = 1", "cannot assign to 'val(CODE)'"), ("val(CODE.end)", "'CODE.end' has no type"), ("len(CODE)", "object of type 'int' has no len()"):
        try:
            raise AssertionError(emu(line))
        except rp6502.ScriptError as e:
            assert e.reason == why, e

def test_memories(emu):
    emu("run to main\ncall to_castle")
    assert emu("uint8(draw)") == 0xA2 and emu("uint8(draw + 1)") == 100
    assert emu("uint8(draw, 2)") == [0xA2, 0x64] and emu("uint16(0x4000)") == 0x64A2
    assert emu("draw + 1") == 0x4001
    assert emu("draw") == {"addr": 0x4000, "size": emu("size(draw)"), "type": "function", "val": None, "overlay": "castle"}
    # Both ways of writing are for an overlay too.
    emu("uint8(draw + 1) = 5\nexpect uint8(draw + 1) == 5\npoke uint8(draw + 1) 6\nexpect uint8(draw + 1) == 6")
    # catches: the first address of an overlay that is read as a number of RAM, whatever is loaded.
    assert emu("uint8(castle + 1)") == 6
    try:
        emu("uint8(cave + 1)")
        raise AssertionError("cave is read while castle is loaded")
    except rp6502.ScriptError as e:
        assert e.reason == "overlay 'cave' is not loaded", e
