# The 6502 and the 6522 against their references are the rtl tree's
# (cpu.sv, via.sv) and the sokol tree's (the emulator's). The libretro core
# runs the emulator's, which the sokol tree tests.
if(NOT RP6502_TEST_TREE STREQUAL "libretro")
    add_subdirectory(wdc)
endif()
add_subdirectory(vga)
add_subdirectory(mem)
add_subdirectory(ria)
add_subdirectory(aud)
add_subdirectory(fs)
add_subdirectory(hid)
add_subdirectory(term)
