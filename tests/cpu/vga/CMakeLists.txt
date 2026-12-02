# The corpus's frames against fixtures.txt's CRCs on the emulator. On the
# fabric only the fixtures that cross from the firmware to the fabric: tb_vga
# in tests/rtl/vga draws the rest against the C renderer.
rp6502_add_mut_test(modes SOURCES test_modes.c
    DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
    DEPENDS rp6502_test_corpus
    TIMEOUT 300
    RTL "what the firmware writes across to the fabric"
    RTL_MACHINE both RTL_SHARDS 2 RTL_TIMEOUT 900)

rp6502_add_mut_test(compare SOURCES test_compare.cpp TIMEOUT 60
    RTL "the syscall ABI's console stream through the fabric's registers"
    RTL_MACHINE mister RTL_TIMEOUT 900)

if(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(progmap LIBS emu_core_test SOURCES test_progmap.c TIMEOUT 60)
endif()
