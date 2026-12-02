# The corpus's frames against fixtures.txt's CRCs on the emulator. On the
# fabric only the fixtures that cross from the firmware to the fabric: tb_vga
# in tests/rtl/vga draws the rest against the C renderer.
if(RP6502_TEST_TREE STREQUAL "rtl")
    rp6502_add_machine_test(modes FIRMWARE MUT SHARDS 2 MACHINE both
        SOURCES test_modes.c
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}" MODES_ON_RTL
        DEPENDS rp6502_test_corpus
        TIMEOUT 900)
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(modes LIBS mut_emu
        SOURCES test_modes.c
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
        DEPENDS rp6502_test_corpus
        TIMEOUT 300)
endif()

if(RP6502_TEST_TREE STREQUAL "rtl")
    if(RP6502_SOFT_CPU)
        rp6502_add_machine_test(compare FIRMWARE MUT MACHINE mister
            SOURCES test_compare.cpp
            TIMEOUT 900)
    endif()
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(compare LIBS mut_emu
        SOURCES test_compare.cpp
        TIMEOUT 60)
endif()

# On the fabric, vsync_rtl in tests/rtl/vga checks $FFE3 and the interrupt.
if(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(vsync LIBS mut_emu
        SOURCES test_vsync.cpp
        DEFS VSYNC_ROM="${VSYNC_ROM}"
        DEPENDS vsync_roms
        TIMEOUT 60)
endif()

if(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(progmap LIBS emu_core_test SOURCES test_progmap.c TIMEOUT 60)
endif()
