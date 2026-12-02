rp6502_add_test(script LIBS emu_core_test ROM ${GAMEPAD_ROM} DEPENDS gamepad_roms
    SOURCES test_script.c ${RP6502_SRC}/host/sokol/cli/script.c
        ${RP6502_SRC}/host/sokol/cli/expr.c
        ${RP6502_SRC}/host/sokol/cli/png.c ${RP6502_SRC}/host/sokol/cli/state.c
    TIMEOUT 60)

rp6502_add_script_test(NAME poke COMMAND poke.txt ${GAMEPAD_ROM})

rp6502_add_script_test(NAME state COMMAND state.txt ${GAMEPAD_ROM})

rp6502_add_script_test(NAME state_mode COMMAND state_mode.txt
    ${RP6502_TEST_CORPUS}/mode3_8bpp.rp6502)

rp6502_add_script_test(NAME state_load_after_stop COMMAND
    state_load_after_stop.txt ${STDIO_ROM})

rp6502_add_script_test(NAME split COMMAND split.txt ${STDIO_ROM})

rp6502_add_script_test(NAME codepage COMMAND codepage.txt ${STDIO_ROM})

rp6502_add_script_test(NAME console COMMAND console.txt ${STDIO_ROM})

rp6502_add_script_test(NAME console_wrap COMMAND console_wrap.txt ${STDIO_ROM})

rp6502_add_script_test(NAME eof COMMAND eof.txt ${STDIO_ROM})

rp6502_add_script_test(NAME headless_eof COMMAND headless_eof.py ${STDIO_ROM})

# A pty stands in for the host's terminal.
if(NOT WIN32)
    foreach(_name console_headless_terminal console_headless_pipe console_window)
        rp6502_add_script_test(NAME ${_name} COMMAND console_roles.py ${STDIO_ROM})
    endforeach()
endif()

rp6502_add_script_test(NAME ctrl COMMAND ctrl.txt ${TTY_KEYS_ROM})

rp6502_add_script_test(NAME repeat COMMAND repeat.py)

rp6502_add_script_test(NAME zero COMMAND zero.txt ${STDIO_ROM})

rp6502_add_script_test(NAME registers COMMAND registers.txt ${ADVENTURE_ROM})

rp6502_add_script_test(NAME unassigned COMMAND unassigned.txt ${ADVENTURE_ROM})
set_tests_properties(script.unassigned PROPERTIES PASS_REGULAR_EXPRESSION
    "[$]FF00 is unassigned")

# The run fails on purpose, and the test checks the failure and the status
# line after it.
rp6502_add_script_test(NAME stuck COMMAND stuck.txt ${ADVENTURE_ROM})
set_tests_properties(script.stuck PROPERTIES PASS_REGULAR_EXPRESSION
    "timed out waiting for \"standing at the end of a road\"\nrp6502-emu: PC=[$][0-9A-F]+ A=[$][0-9A-F]+ X=[$][0-9A-F]+ Y=[$][0-9A-F]+ SP=[$][0-9A-F]+ P=[$][0-9A-F]+ OP=[$]16 BUSY=[$]FE RESB=1")

# The symbols tests use copies of adventure, each with a hand-written .sym
# file, so a script can load another copy and check that the symbols change.
# old.sym has the name and value lines of older tools. A script loads them
# by their paths from its own folder, script.<name> beside symbols. The
# build copies them, with the test ROMs, so an edit to one is no reason to
# configure again.
set(_symbols_out)
foreach(_rom adventure other old)
    set(_out ${CMAKE_CURRENT_BINARY_DIR}/symbols/${_rom})
    add_custom_command(OUTPUT ${_out}.rp6502 ${_out}.sym
        COMMAND ${CMAKE_COMMAND} -E copy ${ADVENTURE_ROM} ${_out}.rp6502
        COMMAND ${CMAKE_COMMAND} -E copy
            ${CMAKE_CURRENT_LIST_DIR}/symbols/${_rom}.sym ${_out}.sym
        DEPENDS ${ADVENTURE_ROM} ${CMAKE_CURRENT_LIST_DIR}/symbols/${_rom}.sym
        COMMENT "Copying the symbols test's ${_rom}"
        VERBATIM)
    list(APPEND _symbols_out ${_out}.rp6502 ${_out}.sym)
endforeach()
add_custom_target(symbols_roms DEPENDS ${_symbols_out})
add_dependencies(rp6502_test_roms symbols_roms)
set(_symbols ${CMAKE_CURRENT_BINARY_DIR}/symbols/adventure.rp6502)
rp6502_add_script_test(NAME symbols COMMAND symbols.txt ${_symbols})
rp6502_add_script_test(NAME symbols_fail COMMAND symbols_fail.py ${_symbols})
rp6502_add_script_test(NAME symbols_python COMMAND symbols_fail.py ${_symbols})
# A Python test with options of its own.
rp6502_add_script_test(NAME options COMMAND options.py)
rp6502_add_script_test(NAME options_run COMMAND options.py
    --miss 5 --memse 1234 ${ADVENTURE_ROM})

rp6502_add_script_test(NAME symbols_keys COMMAND symbols_keys.txt ${KEYBOARD_ROM})

rp6502_add_script_test(NAME locks COMMAND locks.txt ${KEYBOARD_ROM})

function(rp6502_add_cli_test name)
    add_test(NAME cli_${name} COMMAND rp6502-emu ${ARGN})
    set_tests_properties(cli_${name} PROPERTIES
        TIMEOUT 30 LABELS "cli;host.emu")
endfunction()

rp6502_add_cli_test(help --help)

foreach(_case
    "memseed;--memseed;x"
    "memseed_range;--memseed;4294967296"
    "memfill_random;--memfill;random"
    "memseed_and_memfill;--memseed;1;--memfill;0"
    "phi2;--phi2;fast"
    "scale;--scale;abc"
    "cp;--cp;4o7"
    "frames_without_screenshot;--frames;10"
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
    rp6502_add_test(opl SHARDS 1 TIMEOUT 300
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
    # opl.lle_eg_wrap plays about 11 s of audio across the envelope
    # timer's wrap.
    set_property(TEST opl APPEND PROPERTY LABELS slow)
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

rp6502_add_test(mix LIBS emu_core_test SHARDS 8 TIMEOUT 600
    DEFS AUD_ROM_OPL_SPREAD="${OPL_SPREAD_ROM}" AUD_ROM_OPL_FLAT="${OPL_FLAT_ROM}"
    DEPENDS aud_roms)

# The window's side of each, the event queue, the machine's end of it, and the events.
set(EVQ_SOURCES ${RP6502_SRC}/host/sokol/app/evq.c ${RP6502_SRC}/host/sokol/app/evq_machine.c)

rp6502_add_test(gamepad_input LIBS emu_core_test
    SOURCES test_gamepad_input.c ${RP6502_SRC}/host/sokol/app/gamepad.c ${EVQ_SOURCES}
    INCLUDES ${RP6502_VENDOR})

rp6502_add_test(input LIBS emu_core_test
    SOURCES test_input.c ${RP6502_SRC}/host/sokol/app/input.c ${EVQ_SOURCES}
    INCLUDES ${RP6502_VENDOR})

rp6502_add_test(dbg LIBS emu_core_test ROM ${ADVENTURE_ROM} TIMEOUT 60)

rp6502_add_test(dwarf5
    SOURCES test_dwarf5.c
        ${RP6502_SRC}/core/dap/dwarf_info.c ${RP6502_SRC}/core/dap/dwarf_line.c
        ${RP6502_SRC}/core/dap/dwarf_cursor.c ${RP6502_SRC}/core/dap/dwarf_elf.c
    INCLUDES ${RP6502_SRC} ROM host/emu/dwtest.elf)

rp6502_add_test(dwarf_frame
    SOURCES test_dwarf_frame.c
        ${RP6502_SRC}/core/dap/dwarf_frame.c ${RP6502_SRC}/core/dap/dwarf_cursor.c
        ${RP6502_SRC}/core/dap/dwarf_elf.c
    INCLUDES ${RP6502_SRC} ROM host/emu/dwtest.elf)

rp6502_add_test(cc65dbg
    SOURCES test_cc65dbg.c ${RP6502_SRC}/core/dap/cc65dbg.c
    INCLUDES ${RP6502_SRC} ROM host/emu/cc65.dbg
    DEFS TEST_ONCE_FIXTURE="${CMAKE_CURRENT_LIST_DIR}/cc65_once.dbg")

rp6502_add_test(w65c02dasm INCLUDES ${RP6502_SRC} ${RP6502_VENDOR})

set(EXPR_CASES ${CMAKE_CURRENT_BINARY_DIR}/expr_cases.txt)
add_custom_command(OUTPUT ${EXPR_CASES}
    COMMAND ${RP6502_PYTHON}
        ${CMAKE_CURRENT_LIST_DIR}/expr_cases.py --emit ${EXPR_CASES}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/expr_cases.py ${RP6502_PYTHON_LIBS}
    COMMENT "Generating the expression test cases"
    VERBATIM)
add_custom_target(expr_cases DEPENDS ${EXPR_CASES})
rp6502_add_test(expr ROM ${EXPR_CASES} DEPENDS expr_cases
    SOURCES test_expr.c ${RP6502_SRC}/host/sokol/cli/expr.c)
