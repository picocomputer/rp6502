# The tables the generators write for the fabric's font ROM and palettes,
# against font.c and color.c.
if(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(font
        SOURCES test_font.cpp
        INCLUDES ${RP6502_GEN} ${RP6502_SRC} ${RP6502_BENCH}
        LIBS emu_core_test)
    add_dependencies(test_font rp6502_gen_c)
endif()

if(TARGET rp6502-emu)
    rp6502_add_script_test(NAME smooth_paced COMMAND smooth.py)
endif()
