; Overlays that are in memory at the start with only some of their segments.

.include "rp6asm.inc"
import ast, rp6502

.region stage, at=$4000, max=$5000
.overlay title, in=stage, init=rom      ; code that the ROM loads, and room
.segment PLAN
.segment STARS
.end
.overlay level, in=stage                ; over the code of the title
.segment LEVEL
.end
.overlay beyond, in=stage               ; its bytes are only over the room of the title
.segment MIST
.segment BEYOND, at=MIST+sizeof(MIST)
.end
title_copy:  .byte bytes(title.PLAN)
level_copy:  .byte bytes(level)
beyond_copy: .byte bytes(beyond.BEYOND)

.region side, at=$5000, max=$6000
.overlay score, in=side, sentinel=shown, is=1, init=rom   ; the same with a sentinel
.segment DIGITS
.segment SUM
.end
.overlay menu, in=side, sentinel=shown, is=2
.segment MENU
.end
menu_copy:   .byte bytes(menu)

.region far, at=$6000, max=$6F00
.overlay party, in=far                  ; few bytes of the ROM, and many that the program loads
.segment NAMES, init=rom
.segment DANCE
.end
.overlay storm, in=far
.segment STORM
.end
dance_copy:  .byte bytes(party.DANCE)
storm_copy:  .byte bytes(storm)

.overlay house                          ; it has no bytes of its own
.segment LAMPS, at=$6F00, init=none
.region room, at=$7000, max=$7800
.overlay hall, in=room, init=rom
.segment HALL
.end
.overlay yard, in=room
.segment YARD
.end
.end
.overlay ship                           ; its own bytes come later than those in it
.segment HULL, at=$7800
.overlay cabin, init=rom
.segment CABIN, at=$7C00
.end
.end
.overlay street                         ; only an overlay and a region are in it
.overlay shop, sentinel=shown, is=3
.segment SHOP, at=$7D00
.end
.region square, at=$7E00
.overlay stall, in=square
.segment STALL
.end
.end
.overlay pilot, init=rom                ; its room and its code are far apart, and another is between
.segment STICK, at=$20
.segment STEER, at=$6F40
.end
.overlay motor, init=rom
.segment SPARK, at=$20
.segment TURN, at=$6F20
.end
.region deck, at=$8000, max=$8100
.overlay crew, in=deck                  ; bytes of the ROM, and others that the program loads
.segment CAPTAIN, init=rom
.segment SAILORS
.end
.overlay cargo, in=deck                 ; its bytes are behind those of the crew
.segment HOLD
.segment BOXES, at=HOLD+sizeof(HOLD)
.end
crew_copy:   .byte bytes(crew.SAILORS)
cargo_copy:  .byte bytes(cargo.BOXES)
.overlay screen                         ; only room, with a sentinel further in
.overlay mine, sentinel=shown, is=1
.segment ROWS, at=$7F00
.end
.end
.region pen, at=$8100, max=$8200
.overlay flock, in=pen, init=rom        ; the other is only a few of its bytes
.segment SHEEP
.end
.overlay wolf, in=pen
.segment WOLF
.end
wolf_copy:   .byte bytes(wolf)
.overlay barn                           ; what is in it can come before its own bytes
.segment LOFT, at=$7A00
.overlay stable
.segment STALLS, at=$7B00
.end
.end
loft_copy:   .byte bytes(barn.LOFT)
stable_copy: .byte bytes(barn.stable)
yard_copy:   .byte bytes(house.yard)
hull_copy:   .byte bytes(ship.HULL)
shop_copy:   .byte bytes(street.shop)
stall_copy:  .byte bytes(street.stall)

.in title.PLAN
plan:   uint8([1, 2, 3, 4])
twinkle: lda plan
        sta star
        rts
.end
.in title.STARS
star:   uint8 * 100
.end
.in level.LEVEL
wall:   uint8([9] * 40)
.end
.in beyond.MIST
mist:   uint8 * 64
.end
.in beyond.BEYOND
moon:   uint8([8] * 40)
.end

.overlay harbor, init=rom                ; a little in RAM, and the most in extended RAM
.segment PIER, at=$9000
ropes:  uint8([11] * 4)
.segment BOATS, at=$1000, in=XRAM
boats:  uint8([12] * 20)
.end

.segment CODE, at=$0200
reset:  lda shown
main:   bra main
shown:  uint8(1)

.in score.DIGITS
digits: uint8(range(10))
.in score.SUM
total:  uint16
.end
.end
.in menu.MENU
lines:  uint8([7] * 30)
.end

.in party.NAMES
names:  uint8(range(5, 13))
.end
.in party.DANCE
dance:  uint8([6] * 200)
.end
.in storm.STORM
wind:   uint8([5] * 150)
.end

.in house.LAMPS
lamp:   uint8
.end
.in house.hall.HALL
carpet: uint8(range(20, 40))
.end
.in house.yard.YARD
grass:  uint8([4] * 30)
.end
.in ship.HULL
planks: uint8([3] * 100)
.end
.in ship.cabin.CABIN
bunk:   uint8(range(40, 60))
.end
.in street.shop.SHOP
bread:  uint8([2] * 20)
.end
.in street.stall.STALL
fruit:  uint8(range(60, 80))
.end

.in pilot.STICK
angle:  uint8
.end
.in pilot.STEER
steer:  inc angle
        rts
.end
.in motor.SPARK
heat:   uint8
.end
.in motor.TURN
turn:   inc heat
        rts
.end
.in barn.LOFT
hay:    uint8([12] * 50)
.end
.in barn.stable.STALLS
horses: uint8([13] * 20)
.end
.in flock.SHEEP
sheep:  uint8([14] * 60)
.end
.in wolf.WOLF
teeth:  uint8([15] * 12)
.end
.in crew.CAPTAIN
captain: uint8([1, 2, 3, 4])
.end
.in crew.SAILORS
sailors: uint8([10] * 20)
.end
.in cargo.HOLD
        uint8 * 40
.end
.in cargo.BOXES
boxes:  uint8([11] * 20)
.end
.in screen.mine.ROWS
row:    uint8 * 3
.end

def load(emu, at, copy, size):
    emu(f"val({at}, uint8 * {size}) = val({copy}, uint8 * {size})")

def loaded(emu, name):
    """Whether the overlay of a variable is in memory."""
    try:
        emu(f"val({name})")
    except rp6502.ScriptError as e:
        assert e.reason.endswith("is not loaded"), e
        return False
    return True

def there(emu, *names):
    """Of these variables, each in an overlay of its own, the first is in memory and the others are not."""
    for name in names:
        assert loaded(emu, name) == (name == names[0]), name

; catches: an overlay that the ROM loads in part taken for one that is not there, because most of it is
; room or comes later; one that stays when another has its place, or that hides what came over its room.
def test_stages(emu):
    emu("run to main")
    there(emu, "plan", "wall", "moon")
    assert emu("val(plan)") == [1, 2, 3, 4]
    emu("val(star[-1]) = 7\nexpect val(star[99]) == 7")
    emu('profile start\ncall twinkle\nprofile stop "stages.txt"')
    with open("stages.txt", encoding="utf-8") as file:
        rows = [row for row in ast.literal_eval(file.read()) if row["address"] >= 0x4000]
    assert {(row["overlay"], row["function"]) for row in rows} == {("title", "twinkle")} and all("stages.asm:" in row["line"] for row in rows), rows
    load(emu, "$4040", "beyond_copy", 40)
    there(emu, "moon", "plan", "wall")
    # catches: two that are both whole, one of which is there in every other look.
    emu("val($4000, uint8) = val($4000, uint8)\nrun 3")
    there(emu, "moon", "plan", "wall")
    load(emu, "$4000", "level_copy", 40)
    load(emu, "$4040", "level_copy", 40)
    there(emu, "wall", "plan", "moon")
    load(emu, "$4000", "title_copy", emu("sizeof(title.PLAN)"))
    there(emu, "plan", "wall", "moon")

def test_stages_with_a_sentinel(emu):
    emu("run to main")
    there(emu, "digits", "lines")
    assert loaded(emu, "total")
    load(emu, "$5000", "menu_copy", 30)
    there(emu, "digits", "lines")
    emu("val(shown) = 2")
    there(emu, "lines", "digits")

def test_stages_of_rom_and_data(emu):
    emu("run to main")
    there(emu, "names", "wind")
    load(emu, "party.DANCE", "dance_copy", 200)
    there(emu, "names", "wind")
    # catches: an overlay gone with the few bytes that the ROM loaded, while the others are there.
    emu(f"val(names) = {[0] * 8}")
    there(emu, "names", "wind")
    load(emu, "$6000", "storm_copy", 150)
    there(emu, "wind", "names")

; catches: an overlay that the ROM loads inside one of which nothing is in memory yet, or that has only
; room; two that are not in a region and have places of their own, where one hides the other.
def test_stages_inside(emu):
    emu("run to main")
    there(emu, "carpet", "grass")
    assert all(loaded(emu, name) for name in ("lamp", "bunk", "planks"))
    load(emu, "$7000", "yard_copy", 30)
    there(emu, "grass", "carpet")
    # catches: one that the program loaded not there, because the one around it has bytes that come later.
    assert not loaded(emu, "hay") and not loaded(emu, "horses")
    load(emu, "$7B00", "stable_copy", 20)
    assert emu("val(horses)") == [13] * 20
    load(emu, "ship.HULL", "hull_copy", 100)
    assert all(loaded(emu, name) for name in ("lamp", "bunk", "planks"))

; catches: the names of an overlay with no segment of its own taken for names of the first overlay in it.
def test_stages_without_a_segment(emu):
    emu("run to main")
    try:
        raise AssertionError(emu("val(street, uint8)"))
    except rp6502.ScriptError as e:
        assert e.reason == "overlay 'street' is not loaded", e
    load(emu, "$7E00", "stall_copy", 20)
    there(emu, "fruit", "bread")
    assert emu("[val(street + sizeof(street) - 1, uint8), val(street, uint8)]") == [79, emu("val($7D00, uint8)")]

; catches: an overlay hidden by one that has nothing at its addresses, or only room where it has room.
def test_stages_apart(emu):
    emu("run to main")
    emu("call steer\ncall turn\nexpect val(heat) == val(angle)")
    assert emu("[val(steer, uint8), val(turn, uint8)]") == [0xE6, 0xE6]      # inc, of zero page

; catches: an overlay that got its last bytes now taken for the one that was there before, as its first are from the ROM.
def test_stages_loaded_later(emu):
    emu("run to main")
    there(emu, "captain", "boxes")
    load(emu, "$8028", "cargo_copy", 20)
    there(emu, "boxes", "captain")
    load(emu, "$8004", "crew_copy", 20)
    there(emu, "captain", "boxes")
    assert emu("val(sailors)") == [10] * 20

; catches: the sentinel= of an overlay with no bytes not asked, as nothing else tells of the one around it.
def test_stages_of_room(emu):
    emu("run to main")
    assert emu("len(val(row))") == 3
    emu("val(shown) = 2")
    assert not loaded(emu, "row")

; catches: an overlay that loses to another only because one elsewhere came between the two.
def test_stages_of_three(emu):
    emu("run to main")
    there(emu, "sheep", "teeth")
    load(emu, "$8028", "cargo_copy", 20)
    there(emu, "boxes", "captain")
    load(emu, "$8100", "wolf_copy", 12)
    there(emu, "teeth", "sheep")
    emu("val($8100, uint8 * 3) = [14, 14, 14]")
    there(emu, "sheep", "teeth")

; catches: the bytes that an overlay has in extended RAM looked for in RAM.
def test_stages_in_extended_ram(emu):
    emu("run to main")
    assert emu("[val(ropes), val(boats)]") == [[11] * 4, [12] * 20]
    emu(f"val(XRAM+$1000, uint8 * 20) = {[0] * 20}")
    there(emu, "plan", "ropes", "boats")
