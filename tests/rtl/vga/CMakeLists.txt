# The beam, the screen's line behind it and the vsync pulse, and what a 6502
# on the machine sees of the pulse: $FFE3 and the interrupt. No firmware.
rp6502_add_machine_test(raster MACHINE mister TIMEOUT 120)

rp6502_add_module_test(pixtail MACHINE mister
    TOP pixtail
    RTL ${RP6502_ASSETS}/color_pkg.sv ${RP6502_SRC}/core/vga/mode/mode.sv
        ${RP6502_SRC}/core/vga/scan/pixtail.sv
    INCLUDES ${RP6502_GEN}
    DEPENDS rp6502_gen_assets rp6502_gen_c
    TIMEOUT 120)

# The VGA's cases that need the firmware and the fabric together: the
# sprite overrun pins, the terminal's latch and blink, and the font store
# held to font.c in emu_core. One boot, each case in a fork.
rp6502_add_machine_test(vidregs FIRMWARE MACHINE pocket JOBS 2
    SOURCES test_vidregs.cpp
    DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
        CODEPAGE_BOOT_ROM="${CODEPAGE_BOOT_ROM}"
        CODEPAGE_KEPT_ROM="${CODEPAGE_KEPT_ROM}"
    DEPENDS rp6502_test_corpus codepage_roms
    TIMEOUT 360)
if(TARGET test_vidregs)
    target_link_libraries(test_vidregs PRIVATE emu_core_test)
endif()

# tb_vga: vga.sv on the beam with XRAM, each corpus fixture's frame diffed
# line by line against the C renderer's in the same process (the
# emulator's machine, mut_emu), with no 6502, firmware or boot: the
# renderer's home on the fabric, which the machine's own cases (cpu/vga's
# modes) leave to it.
rp6502_add_module_test(vga MACHINE mister
    TOP tb_vga
    RTL ${RP6502_BENCH}/machine.vlt ${RP6502_RTL_VGA}
        ${RP6502_SRC}/core/sys/xram.sv ${CMAKE_CURRENT_LIST_DIR}/tb_vga.sv
    SOURCES test_vga.cpp vga_fixture.c
    LIBS mut_emu
    DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
    DEPENDS rp6502_gen_assets rp6502_test_corpus
    TIMEOUT 360)
