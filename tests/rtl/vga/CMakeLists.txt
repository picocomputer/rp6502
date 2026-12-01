rp6502_add_machine_test(raster MACHINE mister)

rp6502_add_machine_test(vsync_rtl SOURCES test_vsync_rtl.cpp TIMEOUT 120
    MACHINE pocket)

rp6502_add_module_test(pixtail MACHINE mister
    TOP pixtail
    RTL ${RP6502_ASSETS}/color_pkg.sv ${RP6502_SRC}/core/vga/mode/mode.sv
        ${RP6502_SRC}/core/vga/scan/pixtail.sv
    INCLUDES ${RP6502_GEN}
    DEPENDS rp6502_gen_assets rp6502_gen_c
    TIMEOUT 120)

rp6502_add_machine_test(vidregs FIRMWARE MACHINE pocket
    SOURCES test_vidregs.cpp
    DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
    DEPENDS rp6502_test_corpus
    TIMEOUT 900)

rp6502_add_machine_test(fontstore FIRMWARE MACHINE pocket
    SOURCES test_fontstore.cpp
    TIMEOUT 900)
if(TARGET test_fontstore)
    target_link_libraries(test_fontstore PRIVATE emu_core_test)
endif()

rp6502_add_machine_test(blink FIRMWARE MACHINE pocket
    SOURCES test_blink.cpp
    INCLUDES ${RP6502_TESTS_DIR}/cpu/vga
    TIMEOUT 900)
