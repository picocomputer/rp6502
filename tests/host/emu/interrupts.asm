; Fetched opcodes that do not run: the one that an interrupt drops, and the one after
; a WAI or STP that holds the 6502.

.include "rp6asm.inc"

.segment ZEROPAGE, at=$10, bss
turns:  .bss 1
irqs:   .bss 1
mode:   .bss 1                  ; what the program does in each turn
vector: .bss 2

.segment CODE, at=$0200
start:  stz turns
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
    return {row.address: row for row in emu.profile()}

; catches: a second stop in the same turn, where an interrupt dropped the first inc.
def test_one_stop_each_turn(emu):
    emu("wait at main\nprofile start\ncall often")
    first = emu.uint8("turns")
    for turn in range(1, 60):
        emu("wait at main")
        assert emu.uint8("turns") == first + turn
    assert emu.uint8("irqs") > 20
    # Each interrupt is as long as its handler, and the program loses no run to it.
    ran = rows(emu)
    assert ran[emu.value("main")][1:4] == (60, None, 59 * 5 + 1), ran
    assert ran[emu.value("irq")].runs == emu.uint8("irqs"), ran

; catches: a stop, or runs, at what is after a WAI before the interrupt came.
def test_wai(emu):
    emu("wait at main\nprofile start\npoke uint8(mode) 1")
    for turn in range(3):
        emu("wait at goes\nexpect uint8(VIA_IFR) & $40 and cpu.x == 1")
    ran = rows(emu)
    holds, goes = ran[emu.value("holds")], ran[emu.value("goes")]
    assert (holds.runs, goes.runs, goes.cycles) == (3, 3, 2 * 2 + 1), ran
    assert 3 * 19900 < holds.cycles < 3 * 20000, ran

; catches: a WAI or an STP that a call ends, or that keeps the routine from running.
def test_call_while_held(emu):
    for mode, holds, after in (2, "holds", "goes"), (3, "halt", "never"):
        emu(f"""
            wait at main
            profile start
            poke uint8(mode) {mode}
            run 2
            call twice 21
            expect cpu.a == 42 and cpu.pc == {after}
            run 2
            call twice 4
            expect cpu.a == 8 and cpu.pc == {after}
            run 2
            expect cpu.x == 1 and cpu.pc == {after}
        """)
        ran = rows(emu)
        assert emu.value(after) not in ran and ran[emu.value(holds)].runs == 1, ran
        if mode == 2:
            emu("poke uint8(mode) 0\ncall once\nwait at goes\nexpect cpu.x == 1\nwait at main")
            # The interrupt comes while the routine runs, and no other one does.
            emu("poke uint8(mode) 1\nrun 2\ncall long\nwait at goes\nwait at main")

; catches: a store that is taken for the read of the vector, and is not counted.
def test_store_to_the_vector(emu):
    emu("wait at main\nprofile start\ncall point")
    stores = rows(emu)[emu.value("stores")]
    assert (stores.runs, stores.cycles) == (1, 6), stores
