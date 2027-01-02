; Overlays that are in memory at the start with only some of their segments.

.include "rp6asm.inc"
import json, rp6502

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
.segment BEYOND, at=MIST.end
.end
title_copy:  .byte title.PLAN.data
level_copy:  .byte level.data
beyond_copy: .byte beyond.BEYOND.data

.region side, at=$5000, max=$6000
.overlay score, in=side, loaded=shown, is=1, init=rom   ; the same with a sentinel
.segment DIGITS
.segment SUM
.end
.overlay menu, in=side, loaded=shown, is=2
.segment MENU
.end
menu_copy:   .byte menu.data

.region far, at=$6000, max=$6F00
.overlay party, in=far                  ; few bytes of the ROM, and many that the program loads
.segment NAMES, init=rom
.segment DANCE
.end
.overlay storm, in=far
.segment STORM
.end
dance_copy:  .byte party.DANCE.data
storm_copy:  .byte storm.data

.overlay house                          ; it has no bytes of its own
.segment LAMPS, at=$6F00, init=res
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
.overlay shop, loaded=shown, is=3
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
.segment BOXES, at=HOLD.end
.end
crew_copy:   .byte crew.SAILORS.data
cargo_copy:  .byte cargo.BOXES.data
.overlay screen                         ; only room, with a sentinel further in
.overlay mine, loaded=shown, is=1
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
wolf_copy:   .byte wolf.data
.overlay barn                           ; what is in it can come before its own bytes
.segment LOFT, at=$7A00
.overlay stable
.segment STALLS, at=$7B00
.end
.end
loft_copy:   .byte barn.LOFT.data
stable_copy: .byte barn.stable.data
yard_copy:   .byte house.yard.data
hull_copy:   .byte ship.HULL.data
shop_copy:   .byte street.shop.data
stall_copy:  .byte street.stall.data

.in title.PLAN
plan:   uint8  1, 2, 3, 4
twinkle: lda plan
        sta star
        rts
.end
.in title.STARS
star:   .res uint8 * 100
.end
.in level.LEVEL
wall:   uint8  [9] * 40
.end
.in beyond.MIST
mist:   .res uint8 * 64
.end
.in beyond.BEYOND
moon:   uint8  [8] * 40
.end

.overlay harbor, init=rom                ; a little in RAM, and the most in extended RAM
.segment PIER, at=$9000
ropes:  uint8  [11] * 4
.xram
.segment BOATS, at=$1000
boats:  uint8  [12] * 20
.end
.end

.segment CODE, at=$0200
reset:  lda shown
main:   bra main
shown:  uint8  1

.in score.DIGITS
digits: uint8 range(10)
.in score.SUM
total:  .res uint16
.end
.end
.in menu.MENU
lines:  uint8  [7] * 30
.end

.in party.NAMES
names:  uint8  range(5, 13)
.end
.in party.DANCE
dance:  uint8  [6] * 200
.end
.in storm.STORM
wind:   uint8  [5] * 150
.end

.in house.LAMPS
lamp:   .res uint8
.end
.in house.hall.HALL
carpet: uint8 range(20, 40)
.end
.in house.yard.YARD
grass:  uint8  [4] * 30
.end
.in ship.HULL
planks: uint8 [3] * 100
.end
.in ship.cabin.CABIN
bunk:   uint8  range(40, 60)
.end
.in street.shop.SHOP
bread:  uint8  [2] * 20
.end
.in street.stall.STALL
fruit:  uint8  range(60, 80)
.end

.in pilot.STICK
angle:  .res uint8
.end
.in pilot.STEER
steer:  inc angle
        rts
.end
.in motor.SPARK
heat:   .res uint8
.end
.in motor.TURN
turn:   inc heat
        rts
.end
.in barn.LOFT
hay:    uint8  [12] * 50
.end
.in barn.stable.STALLS
horses: uint8 [13] * 20
.end
.in flock.SHEEP
sheep:  uint8  [14] * 60
.end
.in wolf.WOLF
teeth:  uint8  [15] * 12
.end
.in crew.CAPTAIN
captain: uint8  1, 2, 3, 4
.end
.in crew.SAILORS
sailors: uint8  [10] * 20
.end
.in cargo.HOLD
.res uint8 * 40
.end
.in cargo.BOXES
boxes:  uint8  [11] * 20
.end
.in screen.mine.ROWS
row:    .res uint8 * 3
.end

def load(emu, at, copy, size):
    emu(f"uint8({at}) = uint8({copy}, {size})")

def there(emu, *names):
    """Of these variables, each in an overlay of its own, the first is in memory and the others are not."""
    for name in names:
        assert (emu(name)["val"] is not None) == (name == names[0]), name

; catches: an overlay that the ROM loads in part taken for one that is not there, because most of it is
; room or comes later; one that stays when another has its place, or that hides what came over its room.
def test_stages(emu):
    emu("run to main")
    there(emu, "plan", "wall", "moon")
    assert emu("val(plan)") == [1, 2, 3, 4] and emu("overlay(star)") == "title"
    emu("val(star[-1]) = 7\nexpect val(star[99]) == 7")
    emu('profile start\ncall twinkle\nprofile stop "stages.json"')
    with open("stages.json", encoding="utf-8") as file:
        rows = [row for row in json.load(file) if row["address"] >= 0x4000]
    assert {(row["overlay"], row["function"]) for row in rows} == {("title", "twinkle")} and all("stages.asm:" in row["line"] for row in rows), rows
    load(emu, "$4040", "beyond_copy", 40)
    there(emu, "moon", "plan", "wall")
    # catches: two that are both whole, one of which is there in every other look.
    emu("uint8($4000) = uint8($4000)\nrun 3")
    there(emu, "moon", "plan", "wall")
    load(emu, "$4000", "level_copy", 40)
    load(emu, "$4040", "level_copy", 40)
    there(emu, "wall", "plan", "moon")
    load(emu, "$4000", "title_copy", emu("size(title.PLAN)"))
    there(emu, "plan", "wall", "moon")

def test_stages_with_a_sentinel(emu):
    emu("run to main")
    there(emu, "digits", "lines")
    assert emu("val(total)") is not None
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
    assert None not in emu("[val(lamp), val(bunk), val(planks)]")
    load(emu, "$7000", "yard_copy", 30)
    there(emu, "grass", "carpet")
    # catches: one that the program loaded not there, because the one around it has bytes that come later.
    assert [emu(name)["val"] for name in ("hay", "horses")] == [None, None]
    load(emu, "$7B00", "stable_copy", 20)
    assert emu("val(horses)") == [13] * 20
    load(emu, "ship.HULL", "hull_copy", 100)
    assert None not in emu("[val(lamp), val(bunk), val(planks)]")

; catches: the names of an overlay with no segment of its own taken for names of the first overlay in it.
def test_stages_without_a_segment(emu):
    emu("run to main")
    assert emu("[overlay(street), overlay(street.end), overlay(house), val(street)]") == ["street"] * 2 + ["house", None]
    try:
        raise AssertionError(emu("uint8(street)"))
    except rp6502.ScriptError as e:
        assert e.reason == "overlay 'street' is not loaded", e
    load(emu, "$7E00", "stall_copy", 20)
    there(emu, "fruit", "bread")
    assert emu("[uint8(street.end - 1), uint8(street)]") == [79, emu("uint8($7D00)")]

; catches: an overlay hidden by one that has nothing at its addresses, or only room where it has room.
def test_stages_apart(emu):
    emu("run to main")
    emu("call steer\ncall turn\nexpect val(heat) == val(angle)")
    assert emu("[overlay(steer), overlay(turn)]") == ["pilot", "motor"]

; catches: an overlay that got its last bytes now taken for the one that was there before, as its first are from the ROM.
def test_stages_loaded_later(emu):
    emu("run to main")
    there(emu, "captain", "boxes")
    load(emu, "$8028", "cargo_copy", 20)
    there(emu, "boxes", "captain")
    load(emu, "$8004", "crew_copy", 20)
    there(emu, "captain", "boxes")
    assert emu("val(sailors)") == [10] * 20

; catches: the loaded= of an overlay with no bytes not asked, as nothing else tells of the one around it.
def test_stages_of_room(emu):
    emu("run to main")
    assert emu("len(val(row))") == 3 and emu("overlay(row)") == "screen.mine"
    emu("val(shown) = 2")
    assert emu("row")["val"] is None

; catches: an overlay that loses to another only because one elsewhere came between the two.
def test_stages_of_three(emu):
    emu("run to main")
    there(emu, "sheep", "teeth")
    load(emu, "$8028", "cargo_copy", 20)
    there(emu, "boxes", "captain")
    load(emu, "$8100", "wolf_copy", 12)
    there(emu, "teeth", "sheep")
    emu("uint8($8100, 3) = [14, 14, 14]")
    there(emu, "sheep", "teeth")

; catches: the bytes that an overlay has in extended RAM looked for in RAM.
def test_stages_in_extended_ram(emu):
    emu("run to main")
    assert emu("[val(ropes), val(boats)]") == [[11] * 4, [12] * 20]
    emu(f"uint8(xram($1000)) = {[0] * 20}")
    there(emu, "plan", "ropes", "boats")
