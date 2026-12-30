if(RP6502_TEST_TREE STREQUAL "sokol")
    add_test(NAME rom_tool
        COMMAND ${RP6502_PYTHON}
            ${CMAKE_CURRENT_LIST_DIR}/rom_tool_check.py
            --scratch ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(rom_tool PROPERTIES LABELS "gate;cpu.ria")

    rp6502_add_test(features LIBS emu_core_test ROM ${ADVENTURE_ROM})

    rp6502_add_test(clock LIBS emu_core_test ROM ${ADVENTURE_ROM})

    set_source_files_properties(${RP6502_GEN}/unicode_oem.c
        PROPERTIES GENERATED TRUE)
    rp6502_add_test(unicode
        SOURCES test_unicode.c ${RP6502_SRC}/core/str/unicode.c
            ${RP6502_GEN}/unicode_oem.c ${RP6502_VENDOR}/fatfs/ffunicode.c
        INCLUDES ${RP6502_SRC}/host/pocket ${RP6502_SRC} ${RP6502_VENDOR}
            ${RP6502_GEN}
        DEFS ${RP6502_OSAL_FAT_SAVE_DEFINITIONS})
    add_dependencies(test_unicode rp6502_gen_c)
    set_source_files_properties(${RP6502_VENDOR}/fatfs/ffunicode.c
        TARGET_DIRECTORY test_unicode PROPERTIES COMPILE_DEFINITIONS
        "ff_oem2uni=ref_oem2uni;ff_uni2oem=ref_uni2oem;ff_wtoupper=ref_wtoupper")

    set_source_files_properties(${RP6502_GEN}/layout_db.c
        PROPERTIES GENERATED TRUE)
    # layout.c as the Pocket builds it, whose drivers.h names FatFs.
    set(LAYOUT_TEST_DEFS PICO_PROGRAM_NAME="RP6502-FPGA" RP6502_LOCALE=EN
        ${RP6502_OSAL_FAT_SAVE_DEFINITIONS})
    rp6502_add_test(layout
        SOURCES test_layout.c ${RP6502_SRC}/core/hid/layout.c
            ${RP6502_GEN}/layout_db.c
        INCLUDES ${RP6502_SRC}/host/pocket ${RP6502_SRC} ${RP6502_GEN}
            ${RP6502_VENDOR}
        DEFS ${LAYOUT_TEST_DEFS})
    add_dependencies(test_layout rp6502_gen_c)
endif()

rp6502_add_mut_test(time SOURCES test_time.cpp
    DEFS TIME_ROM="${STRFTIME_ROM}" DEPENDS strftime_rom)
rp6502_add_mut_test(xreg SOURCES test_xreg.cpp
    DEFS XREG_ROM="${XREG_ROM}" DEPENDS xreg_rom)
rp6502_add_mut_test(exitop SOURCES test_exitop.cpp
    DEFS EXITOP_ROM="${EXITOP_ROM}" DEPENDS exitop_rom)
rp6502_add_mut_test(opirq SOURCES test_opirq.cpp
    RTL "the soft CPU's latch and release of a finished op beside a running 6502"
    RTL_MACHINE pocket
    DEFS OPIRQ_ROM="${OPIRQ_ROM}" DEPENDS opirq_rom)

if(RP6502_TEST_TREE STREQUAL "rtl")
    rp6502_add_machine_test(hello MACHINE mister)
endif()

if(RP6502_TEST_TREE STREQUAL "rtl" AND RP6502_SOFT_CPU)
    rp6502_add_machine_test(rom FIRMWARE MACHINE pocket JOBS 1)
endif()

if(TARGET rp6502-emu)
    rp6502_add_script_test(NAME adventure COMMAND adventure.txt ${ADVENTURE_ROM})
    rp6502_add_script_test(NAME argv COMMAND argv.asm)
    rp6502_add_script_test(NAME exec_passes_descriptors COMMAND fds.asm)
    rp6502_add_script_test(NAME canvas COMMAND canvas.asm)
    rp6502_add_script_test(NAME chain COMMAND chain.asm)
    rp6502_add_script_test(NAME chain_quit COMMAND chain.asm)
    rp6502_add_script_test(NAME chain_break COMMAND chain.asm)
    rp6502_add_script_test(NAME clk COMMAND clk.asm)
    rp6502_add_script_test(NAME seed COMMAND seed.asm)
    rp6502_add_script_test(NAME seed_option COMMAND seed.asm)
    rp6502_add_script_test(NAME seed_range COMMAND seed.asm)
    rp6502_add_script_test(NAME leftover COMMAND seed.asm)
    rp6502_add_script_test(NAME failure_line COMMAND seed.asm)
    rp6502_add_script_test(NAME exit_checks COMMAND seed.asm)
    rp6502_add_script_test(NAME discard COMMAND seed.asm)
    rp6502_add_script_test(NAME memfill COMMAND seed.asm)
    rp6502_add_script_test(NAME status COMMAND seed.asm)
    rp6502_add_script_test(NAME load_errors COMMAND seed.asm)
    foreach(_test emu_run emu_fails emu_unset emu_shot emu_wav)
        rp6502_add_script_test(NAME ${_test} COMMAND emu_class.asm)
    endforeach()
    rp6502_add_script_test(NAME sigint COMMAND sigint.asm)
    rp6502_add_script_test(NAME stdio COMMAND stdio.asm)
    rp6502_add_script_test(NAME tty_pipe COMMAND tty_pipe.asm)
    rp6502_add_script_test(NAME close_console COMMAND close_console.asm)
    rp6502_add_script_test(NAME tty_keys COMMAND tty_keys.asm)
    rp6502_add_script_test(NAME zeroread COMMAND zeroread.asm)
endif()
