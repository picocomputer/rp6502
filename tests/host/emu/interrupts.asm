; Fetched opcodes that do not run: the one that an interrupt drops, and the one after
; a WAI or STP that holds the 6502.

.include "rp6asm.inc"
import ast, types

.segment ZEROPAGE, at=$10
turns:  uint8
irqs:   uint8
mode:   uint8                   ; what the program does in each turn
vector: uint16

.segment CODE, at=$0200
reset:  stz turns
        stz irqs
        stz mode
        lda #<irq
        sta IRQ_VECTOR
        lda #>irq
        sta IRQ_VECTOR+1
        cli
main:   inc turns
        lda mode
        beq main
        dec
        beq soon
        dec
        beq held
        ldx #1
halt:   stp
never:  ldx #2
soon:   jsr once
held:   ldx #1
holds:  wai
goes:   ldx #3
        bra main

irq:    pha
        inc irqs
        lda VIA_T1CL
        pla
        rti

often:  lda #$40                ; an interrupt every 39 cycles, so it comes all over the loop
        sta VIA_CR
        lda #37
        ldx #0
        bra timer
once:   stz VIA_CR             ; one, 20,000 cycles from now
        lda #<20000
        ldx #>20000
timer:  sta VIA_T1CL
        stx VIA_T1CH
        lda #$C0
        sta VIA_IER
        rts

twice:  asl
        rts

long:   ldy #100                ; 128,000 cycles
@y:     ldx #0
@x:     dex
        bne @x
        dey
        bne @y
        rts

point:  lda #<IRQ_VECTOR
        sta vector
        lda #>IRQ_VECTOR
        sta vector+1
        lda #<irq
        ldy #0
stores: sta (vector),y
        rts

def rows(emu):
    emu('profile stop "profile.txt"')
    with open("profile.txt", encoding="utf-8") as f:
        return {row["address"]: types.SimpleNamespace(**row) for row in ast.literal_eval(f.read())}

; catches: a second stop in the same turn, where an interrupt dropped the first inc.
def test_one_stop_each_turn(emu):
    emu("run to main\nprofile start\ncall often")
    first = emu("val(turns)")
    for turn in range(1, 60):
        emu("run to main")
        assert emu("val(turns)") == first + turn
    assert emu("val(irqs)") > 20
    # Each interrupt is as long as its handler, and the program loses no run to it.
    ran = rows(emu)
    assert (ran[emu.sym["main"]].runs, ran[emu.sym["main"]].taken, ran[emu.sym["main"]].cycles) == (60, None, 59 * 5 + 1), ran
    assert ran[emu.sym["irq"]].runs == emu("val(irqs)"), ran

; catches: a stop, or runs, at what is after a WAI before the interrupt came.
def test_wai(emu):
    emu("run to main\nprofile start\nval(mode) = 1")
    for turn in range(3):
        emu("run to goes\nexpect val(VIA_IFR, uint8) & $40 and status.x == 1")
    ran = rows(emu)
    holds, goes = ran[emu.sym["holds"]], ran[emu.sym["goes"]]
    assert (holds.runs, goes.runs, goes.cycles) == (3, 3, 2 * 2 + 1), ran
    assert 3 * 19900 < holds.cycles < 3 * 20000, ran

; catches: a WAI or an STP that a call ends, or that keeps the routine from running.
def test_call_while_held(emu):
    for mode, holds, after in (2, "holds", "goes"), (3, "halt", "never"):
        emu(f"""
            run to main
            profile start
            val(mode) = {mode}
            run 2
            call twice 21
            expect status.a == 42 and status.pc == {after}
            run 2
            call twice 4
            expect status.a == 8 and status.pc == {after}
            run 2
            expect status.x == 1 and status.pc == {after}
        """)
        ran = rows(emu)
        assert emu.sym[after] not in ran and ran[emu.sym[holds]].runs == 1, ran
        if mode == 2:
            emu("val(mode) = 0\ncall once\nrun to goes\nexpect status.x == 1\nrun to main")
            # The interrupt comes while the routine runs, and no other one does.
            emu("val(mode) = 1\nrun 2\ncall long\nrun to goes\nrun to main")

; catches: a store that is taken for the read of the vector, and is not counted.
def test_store_to_the_vector(emu):
    emu("run to main\nprofile start\ncall point")
    stores = rows(emu)[emu.sym["stores"]]
    assert (stores.runs, stores.cycles) == (1, 6), stores
