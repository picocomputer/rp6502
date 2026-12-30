if(NOT TARGET rp6502_libretro)
    return()
endif()

set(RP6502_RETRO_DEFS RETRO_SO="$<TARGET_FILE:rp6502_libretro>")

rp6502_add_test(abi
    SOURCES test_abi.c
    LIBS ${CMAKE_DL_LIBS}
    INCLUDES ${RP6502_BENCH} ${RP6502_LIBRETRO_INCLUDE}
    DEFS ${RP6502_RETRO_DEFS}
    DEPENDS rp6502_libretro)

rp6502_add_test(load
    SOURCES test_load.cpp
    LIBS ${CMAKE_DL_LIBS} rp6502_bench_sym
    INCLUDES ${RP6502_BENCH} ${RP6502_LIBRETRO_INCLUDE}
    DEFS ${RP6502_RETRO_DEFS}
        LOAD_ARGV_ROM="${LOAD_ARGV_ROM}" LOAD_SAVE_ROM="${LOAD_SAVE_ROM}"
        LOAD_EXEC_ROM="${LOAD_EXEC_ROM}" LOAD_CHDIR_ROM="${LOAD_CHDIR_ROM}"
    DEPENDS rp6502_libretro
        load_argv_rom load_save_rom load_exec_rom load_chdir_rom)

rp6502_add_test(run
    SOURCES test_run.c
    LIBS ${CMAKE_DL_LIBS}
    INCLUDES ${RP6502_BENCH} ${RP6502_LIBRETRO_INCLUDE}
    DEFS ${RP6502_RETRO_DEFS} ROMS_DIR="${RP6502_TEST_CORPUS}"
        AUD_ROM_OPL="${OPL_ROM}"
        AUD_ROM_PSG="${PSG_ROM}"
    DEPENDS rp6502_libretro opl_rom psg_rom rp6502_test_corpus)

rp6502_add_test(input
    SOURCES test_input.c
    LIBS ${CMAKE_DL_LIBS}
    INCLUDES ${RP6502_BENCH} ${RP6502_LIBRETRO_INCLUDE}
    DEFS ${RP6502_RETRO_DEFS} ADVENTURE_ROM="${ADVENTURE_ROM}"
        KEYBOARD_ROM="${KEYBOARD_ROM}"
        GAMEPAD_ROM="${GAMEPAD_ROM}"
        MOUSE_ROM="${MOUSE_ROM}" TABLET_ROM="${TABLET_ROM}"
    DEPENDS rp6502_libretro keyboard_rom gamepad_rom mouse_rom
        tablet_rom)

rp6502_add_test(options
    SOURCES test_options.c
    LIBS ${CMAKE_DL_LIBS}
    INCLUDES ${RP6502_BENCH} ${RP6502_LIBRETRO_INCLUDE}
    DEFS ${RP6502_RETRO_DEFS} ROMS_DIR="${RP6502_TEST_CORPUS}"
        GAMEPAD_ROM="${GAMEPAD_ROM}"
    DEPENDS rp6502_libretro gamepad_rom rp6502_test_corpus)

rp6502_add_test(pointer
    SOURCES test_pointer.c
    LIBS ${CMAKE_DL_LIBS}
    INCLUDES ${RP6502_BENCH} ${RP6502_LIBRETRO_INCLUDE}
    DEFS ${RP6502_RETRO_DEFS}
        MOUSE_ROM="${MOUSE_ROM}" TABLET_ROM="${TABLET_ROM}"
        CONSOLE_ROM="${CONSOLE_ROM}" CONSOLE_PACED_ROM="${CONSOLE_PACED_ROM}"
    DEPENDS rp6502_libretro mouse_rom tablet_rom console_rom
        console_paced_rom)

execute_process(COMMAND ${Python3_EXECUTABLE} -c "import yaml"
    RESULT_VARIABLE _have_yaml OUTPUT_QUIET ERROR_QUIET)
if(_have_yaml EQUAL 0)
    add_test(NAME libretro_targets
        COMMAND ${RP6502_PYTHON}
            ${CMAKE_CURRENT_LIST_DIR}/libretro_targets_gate.py
            --gitlab ${RP6502_ROOT}/.gitlab-ci.yml
            --github ${RP6502_ROOT}/.github/workflows/ci.yml)
    set_tests_properties(libretro_targets PROPERTIES LABELS "gate;host.libretro")
endif()

rp6502_add_test(state
    SOURCES test_state.c
    LIBS ${CMAKE_DL_LIBS}
    INCLUDES ${RP6502_BENCH} ${RP6502_LIBRETRO_INCLUDE}
    DEFS ${RP6502_RETRO_DEFS} ADVENTURE_ROM="${ADVENTURE_ROM}"
        AUD_ROM_PSG="${PSG_ROM}"
    DEPENDS rp6502_libretro psg_rom)
