rp6502_test_rom(routines host/emu/routines.asm)
rp6502_add_test(script LIBS emu_core_test ROM ${GAMEPAD_ROM} DEPENDS gamepad_rom routines_rom
    SOURCES test_script.c ${RP6502_EMU_SCRIPT} DEFS TEST_ROUTINES="${ROUTINES_ROM}")

rp6502_add_script_test(NAME poke COMMAND poke.txt ${GAMEPAD_ROM})

rp6502_add_script_test(NAME state COMMAND state.py ${GAMEPAD_ROM})

rp6502_add_script_test(NAME state_mode COMMAND state.py
    ${RP6502_TEST_CORPUS}/mode3_8bpp.rp6502)

rp6502_add_script_test(NAME state_load_after_stop COMMAND
    state_load_after_stop.txt ${STDIO_ROM})

rp6502_add_script_test(NAME capture COMMAND capture.txt ${STDIO_ROM})

rp6502_add_script_test(NAME answers COMMAND lines.py ${ADVENTURE_ROM})
rp6502_add_script_test(NAME help COMMAND lines.py ${ADVENTURE_ROM})
rp6502_add_script_test(NAME file COMMAND lines.py ${STDIO_ROM})
rp6502_add_script_test(NAME devices COMMAND lines.py ${GAMEPAD_ROM})

rp6502_add_script_test(NAME headless_eof COMMAND headless_eof.py ${STDIO_ROM})
rp6502_add_script_test(NAME headless_frames COMMAND headless_eof.py ${STDIO_ROM})

# A pty stands in for the host's terminal.
if(NOT WIN32)
    foreach(_name console_headless_terminal console_headless_pipe console_window)
        rp6502_add_script_test(NAME ${_name} COMMAND console_roles.py ${STDIO_ROM})
    endforeach()
endif()

rp6502_add_script_test(NAME repeat COMMAND repeat.py)

rp6502_add_script_test(NAME registers COMMAND registers.txt ${ADVENTURE_ROM})

rp6502_add_script_test(NAME unassigned COMMAND unassigned.txt ${ADVENTURE_ROM})
set_tests_properties(script.unassigned PROPERTIES PASS_REGULAR_EXPRESSION
    "address [$]FF00 is unassigned")

# The run fails on purpose, and the test checks the failure and the status
# line after it.
rp6502_add_script_test(NAME stuck COMMAND stuck.txt ${ADVENTURE_ROM})
set_tests_properties(script.stuck PROPERTIES PASS_REGULAR_EXPRESSION
    "wait \"standing at the end of a road\" timed out after 60 frames\nPC=[$][0-9A-F]+ A=[$][0-9A-F]+ X=[$][0-9A-F]+ Y=[$][0-9A-F]+ SP=[$][0-9A-F]+ P=[$][0-9A-F]+ OP=[$]16 BUSY=[$]FE RESB=1")

# The symbols tests use copies of adventure, each with an ELF file that
# symbols_elf.py makes, so a script can load another copy and check that the
# symbols change. A script loads them by their paths from its own folder,
# script.<name> beside symbols.
set(_folder ${CMAKE_CURRENT_BINARY_DIR}/symbols)
file(MAKE_DIRECTORY ${_folder})
set(_symbols_out ${_folder}/adventure.rp6502 ${_folder}/other.rp6502
    ${_folder}/adventure.elf ${_folder}/other.elf)
add_custom_command(OUTPUT ${_symbols_out}
    COMMAND ${CMAKE_COMMAND} -E copy ${ADVENTURE_ROM} ${_folder}/adventure.rp6502
    COMMAND ${CMAKE_COMMAND} -E copy ${ADVENTURE_ROM} ${_folder}/other.rp6502
    COMMAND ${RP6502_PYTHON} ${CMAKE_CURRENT_LIST_DIR}/symbols_elf.py ${_folder}
    DEPENDS ${ADVENTURE_ROM} ${CMAKE_CURRENT_LIST_DIR}/symbols_elf.py ${RP6502_PYTHON_LIBS}
    COMMENT "Making the programs of the symbols tests"
    VERBATIM)
add_custom_target(symbols_roms DEPENDS ${_symbols_out})
add_dependencies(rp6502_test_roms symbols_roms)
set(_symbols ${CMAKE_CURRENT_BINARY_DIR}/symbols/adventure.rp6502)
rp6502_add_script_test(NAME symbols COMMAND symbols.txt ${_symbols})
rp6502_add_script_test(NAME symbols_fail COMMAND symbols_fail.py ${_symbols})
# A Python test with options of its own.
rp6502_add_script_test(NAME options COMMAND options.py
    --miss 5 --memse 1234 ${ADVENTURE_ROM})

foreach(_test routines registers_of_the_6502 canvas_size call_that_does_not_return state_after_call call_in_another_machine profile profile_of_a_swap
    profile_of_the_next_program types parts_of_the_memory_map memories)
    rp6502_add_script_test(NAME ${_test} COMMAND routines.asm)
endforeach()
foreach(_test one_stop_each_turn wai call_while_held store_to_the_vector)
    rp6502_add_script_test(NAME ${_test} COMMAND interrupts.asm)
endforeach()

# Overlays that the ROM loads in part.
foreach(_test stages stages_with_a_sentinel stages_of_rom_and_data stages_inside stages_without_a_segment stages_apart stages_loaded_later stages_of_room stages_of_three stages_in_extended_ram)
    rp6502_add_script_test(NAME ${_test} COMMAND stages.asm)
endforeach()

rp6502_add_script_test(NAME symbols_keys COMMAND symbols_keys.txt ${KEYBOARD_ROM})

rp6502_add_script_test(NAME locks COMMAND locks.txt ${KEYBOARD_ROM})

function(rp6502_add_cli_test name)
    add_test(NAME cli_${name} COMMAND rp6502-emu ${ARGN})
    set_tests_properties(cli_${name} PROPERTIES LABELS "cli;host.emu")
endfunction()

rp6502_add_cli_test(help --help)

foreach(_case
    "seed;--seed;x"
    "memseed;--memseed;x"
    "memseed_range;--memseed;4294967296"
    "memfill_random;--memfill;random"
    "memseed_and_memfill;--memseed;1;--memfill;0"
    "phi2;--phi2;fast"
    "scale;--scale;abc"
    "cp;--cp;4o7"
    "frames_with_window;--frames;10"
    "headless_with_script;--headless;--script;-"
    "headless_with_crc;--headless;--crc"
    "aspect;--aspect;5:4"
    "aspect_empty;--aspect=")
    list(POP_FRONT _case _name)
    rp6502_add_cli_test(${_name} ${_case} ${RP6502_TEST_CORPUS}/mode3_8bpp.rp6502)
    set_tests_properties(cli_${_name} PROPERTIES WILL_FAIL TRUE)
endforeach()

# CMake regular expressions have no {n} repetition, so the CRC's eight hex
# digits are written out as eight character classes.
rp6502_add_cli_test(crc --crc --frames 10
    ${RP6502_TEST_CORPUS}/mode3_8bpp.rp6502)
set_tests_properties(cli_crc PROPERTIES PASS_REGULAR_EXPRESSION
    "^[0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F]\n")
rp6502_add_cli_test(phi2_zero --phi2 0 --crc --frames 1
    ${RP6502_TEST_CORPUS}/mode3_8bpp.rp6502)

# --aspect 16:9 makes the console 640x360, with 22 rows of 80 columns centered
# at lines 4 to 356. mode0_return ends on the console with its text there and
# the cursor off, so the frame is the same on every run and its CRC is pinned.
rp6502_add_cli_test(aspect_crc --aspect 16:9 --crc --frames 10
    ${RP6502_TEST_CORPUS}/mode0_return.rp6502)
set_tests_properties(cli_aspect_crc PROPERTIES PASS_REGULAR_EXPRESSION
    "^4E5A97C7\n")

add_test(NAME cli_fill_is_decimal COMMAND rp6502-emu
    --memfill 010
    --script ${CMAKE_CURRENT_LIST_DIR}/fill.txt
    ${RP6502_TEST_CORPUS}/mode3_8bpp.rp6502)
set_tests_properties(cli_fill_is_decimal PROPERTIES LABELS "cli;host.emu")

rp6502_add_test(units
    SOURCES test_units.c ${RP6502_SRC}/host/sokol/cli/cli.c
    LIBS emu_core_test ROM ${ADVENTURE_ROM})
if(WIN32)
    target_link_libraries(test_units PRIVATE wingetopt)
    target_compile_definitions(test_units PRIVATE _BSD_SOURCE)
endif()

rp6502_add_test(sys LIBS emu_core_test)

rp6502_add_test(term LIBS emu_core_test)

rp6502_add_test(sst LIBS emu_core_test ROM ${ADVENTURE_ROM})

# YM3812-LLE, nukeykt's gate-level model of the die, is the oracle for the
# OPL2 engine. It is GPL-2 and is compiled into this test only.
rp6502_submodule(vendor/YM3812-LLE SENTINEL fmopl2.c
    WANTS "the OPL2 test" OPTIONAL RESULT RP6502_HAVE_LLE)
if(RP6502_HAVE_LLE)
    set(_lle ${RP6502_VENDOR}/YM3812-LLE)
    rp6502_add_test(opl SHARDS 1
        SOURCES test_opl.c opl_traced.c opl_lle.c opl_model.c
            opl_script.c ${_lle}/fmopl2.c
        INCLUDES ${_lle} ${RP6502_GEN} ${RP6502_SRC}/host/sokol)
    add_dependencies(test_opl rp6502_gen_c)
    if(NOT WIN32)
        target_link_libraries(test_opl PRIVATE m)
    endif()
    # The die model runs 3x slower unoptimised. An MSVC Debug build keeps its
    # flags, because /RTC1 refuses /O2.
    if(MSVC)
        set_source_files_properties(${_lle}/fmopl2.c PROPERTIES
            COMPILE_OPTIONS "/w;$<$<NOT:$<CONFIG:Debug>>:/O2>")
    else()
        set_source_files_properties(${_lle}/fmopl2.c PROPERTIES
            COMPILE_OPTIONS "-O2;-w")
    endif()
else()
    message(WARNING "YM3812-LLE absent — the OPL2 test skipped.")
endif()

# Every static and global of the core is in a row of its unit's savestate
# table. The check builds each unit again, so it needs the compile commands,
# and it reads the objects with nm, which MSVC has not.
if(CMAKE_EXPORT_COMPILE_COMMANDS AND NOT MSVC AND NOT EMSCRIPTEN)
    add_test(NAME sst_inventory
        COMMAND ${RP6502_PYTHON}
            ${RP6502_ROOT}/tests/sst_inventory.py
            ${CMAKE_BINARY_DIR}/compile_commands.json
            ${RP6502_SRC}
            /emu_core.dir/)
    set_tests_properties(sst_inventory PROPERTIES LABELS "gate;host.emu")
endif()

rp6502_add_test(roster INCLUDES ${CMAKE_CURRENT_LIST_DIR}/roster)

rp6502_add_test(div64 SOURCES test_div64.c ${RP6502_SRC}/core/sys/div64.c
    INCLUDES ${RP6502_SRC}/host/sokol)

rp6502_add_test(pace SOURCES test_pace.c
    INCLUDES ${RP6502_SRC}/host/sokol)

# The debugger's scheduler has no ImGui in it, and is run alone here.
rp6502_add_test(sched SOURCES test_sched.c ${RP6502_SRC}/host/sokol/dbg/sched.cc
    INCLUDES ${RP6502_SRC}/host/sokol)

rp6502_add_test(ring SOURCES test_ring.c ${RP6502_SRC}/core/sys/ring.c
    INCLUDES ${RP6502_SRC}/host/sokol)

rp6502_add_test(com LIBS emu_core_test)

# The debug console's block, with rings small enough to wrap.
rp6502_add_test(dcon SOURCES test_dcon.c ${RP6502_SRC}/core/com/dcon.c
    INCLUDES ${RP6502_SRC}/host/sokol
    DEFS RP6502_CONSOLE_DEBUG=1 RP6502_CONSOLE_DEBUG_OUT=16
        RP6502_CONSOLE_DEBUG_IN=8)

# The core manifold with a debug console, emu_core's, whose block the test
# gives it.
rp6502_add_test(dcon_manifold LIBS emu_core_test)

rp6502_add_test(mouse LIBS emu_core_test)

rp6502_add_test(rln LIBS emu_core_test)

rp6502_add_test(tio SOURCES test_tio.c ${RP6502_SRC}/core/com/tio.c
    INCLUDES ${RP6502_SRC}/host/sokol)

rp6502_add_test(clk LIBS emu_core_test)

rp6502_add_test(tim LIBS emu_core_test)

rp6502_add_test(attr LIBS emu_core_test)

rp6502_add_test(pcm_mix LIBS emu_core_test ROM ${ADVENTURE_ROM})
if(NOT WIN32)
    target_link_libraries(test_pcm_mix PRIVATE m)
endif()

rp6502_add_test(log SINK
    DEFS RP6502_LOG_LEVEL=RP6502_LOG_WARN RP6502_LOG_LEVEL_loud=RP6502_LOG_DEBUG)

rp6502_add_test(render LIBS emu_core_test ROM ${ADVENTURE_ROM})

rp6502_add_test(pointer LIBS emu_core_test INCLUDES ${RP6502_GEN})

rp6502_add_test(mix LIBS emu_core_test SHARDS 8
    DEFS AUD_ROM_OPL_SPREAD="${OPL_SPREAD_ROM}" AUD_ROM_OPL_FLAT="${OPL_FLAT_ROM}"
    DEPENDS opl_spread_rom opl_flat_rom)

# The window's side of each, the event queue, the machine's end of it, and the events.
set(EVQ_SOURCES ${RP6502_SRC}/host/sokol/app/evq.c ${RP6502_SRC}/host/sokol/app/evq_machine.c)

rp6502_add_test(gamepad_input LIBS emu_core_test
    SOURCES test_gamepad_input.c ${RP6502_SRC}/host/sokol/app/gamepad.c ${EVQ_SOURCES}
    INCLUDES ${RP6502_VENDOR})

rp6502_add_test(input LIBS emu_core_test
    SOURCES test_input.c ${RP6502_SRC}/host/sokol/app/input.c ${EVQ_SOURCES}
    INCLUDES ${RP6502_VENDOR})

# An executable of its own because the emulator serves the Debug Adapter Protocol
# only from a window. Its machine is a fork.
if(TARGET cppdap AND NOT WIN32)
    rp6502_test_library(cppdap)
    rp6502_add_test(dap LIBS emu_core_test cppdap_test ROM ${ROUTINES_ROM} DEPENDS routines_rom stdio_rom symbols_roms
        SOURCES test_dap.cpp ${RP6502_SRC}/core/dap/dap.cpp ${RP6502_EMU_SCRIPT}
        INCLUDES ${RP6502_VENDOR}
        DEFS TEST_ASM="${CMAKE_CURRENT_LIST_DIR}/routines.asm" TEST_STDIO="${STDIO_ROM}"
             TEST_OPTIMIZED="${CMAKE_CURRENT_LIST_DIR}/dwopt.rp6502" TEST_OTHER="${_folder}/other.rp6502")
endif()

rp6502_test_rom(overlays host/emu/overlays.asm)
# Overlays inside overlays, with sentinel=, which overlays.asm has none of.
rp6502_test_rom(dialects host/emu/dialects.asm)
# Segments of XRAM, with and without a name.
rp6502_test_rom(xsegments host/emu/xsegments.asm)
# Overlays that the ROM loads in part.
rp6502_test_rom(stages host/emu/stages.asm)
rp6502_add_test(program LIBS emu_core_test ROM host/emu/dwtest.elf DEPENDS overlays_rom dialects_rom xsegments_rom stages_rom symbols_roms
    SOURCES test_program.c ${RP6502_EMU_SCRIPT} DEFS TEST_OVERLAYS="${OVERLAYS_ROM}" TEST_DIALECTS="${DIALECTS_ROM}"
        TEST_XSEGMENTS="${XSEGMENTS_ROM}" TEST_STAGES="${STAGES_ROM}" TEST_OPTIMIZED="${CMAKE_CURRENT_LIST_DIR}/dwopt.elf"
        TEST_SYMBOLS="${_folder}/adventure.elf")

# With the machine's end of the event queue, which boots a ROM that the window
# opens, two ROMs that have an ELF file beside them, and the script language,
# whose expressions are the places that are typed.
rp6502_add_test(dbg LIBS emu_core_test ROM ${ADVENTURE_ROM} DEPENDS overlays_rom dialects_rom
    SOURCES test_dbg.c ${EVQ_SOURCES} ${RP6502_EMU_SCRIPT}
    DEFS TEST_OVERLAYS="${OVERLAYS_ROM}" TEST_DIALECTS="${DIALECTS_ROM}")

rp6502_add_test(dwarf_frame LIBS emu_core_test
    INCLUDES ${RP6502_VENDOR} ROM host/emu/dwtest.rp6502
    DEFS TEST_ELF="${CMAKE_CURRENT_LIST_DIR}/dwtest.elf")

rp6502_add_test(w65c02dasm INCLUDES ${RP6502_SRC} ${RP6502_VENDOR})

set(EXPR_CASES ${CMAKE_CURRENT_BINARY_DIR}/expr_cases.txt)
add_custom_command(OUTPUT ${EXPR_CASES}
    COMMAND ${RP6502_PYTHON}
        ${CMAKE_CURRENT_LIST_DIR}/expr_cases.py --emit ${EXPR_CASES}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/expr_cases.py ${RP6502_PYTHON_LIBS}
    COMMENT "Generating the expression test cases"
    VERBATIM)
add_custom_target(expr_cases DEPENDS ${EXPR_CASES})
rp6502_add_test(expr LIBS emu_core_test ROM ${EXPR_CASES} DEPENDS expr_cases
    SOURCES test_expr.c ${RP6502_SRC}/host/sokol/cli/class.c ${RP6502_SRC}/host/sokol/cli/expr.c
        ${RP6502_SRC}/host/sokol/cli/value.c)
