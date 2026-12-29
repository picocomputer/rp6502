# Each tree builds only its own tests (tests/AGENTS.md): rtl the ones that
# need a model, sokol the C and emulator tests, libretro the core's. The
# root that includes this file says which it is.
if(NOT RP6502_TEST_TREE MATCHES "^(rtl|sokol|libretro)$")
    message(FATAL_ERROR "RP6502_TEST_TREE is rtl, sokol or libretro, "
        "not '${RP6502_TEST_TREE}'")
endif()

# The rtl tree serves two machines, the Pocket and the MiSTer, and CI runs
# it as one job for each (.github/workflows/ci.yml). RP6502_RTL_JOB names
# the machine whose tests the tree configures and builds, or all. Each of
# its tests is a machine's: its folder's LABELS say which, or its MACHINE.
# A test both machines share goes to one or the other, so the two jobs take
# about the same time, or, sharded, deals its shards between them (both).
if(RP6502_TEST_TREE STREQUAL "rtl")
    set(RP6502_RTL_JOB all CACHE STRING
        "The machine whose tests this tree builds: pocket, mister or all")
    set_property(CACHE RP6502_RTL_JOB PROPERTY STRINGS pocket mister all)
    if(NOT RP6502_RTL_JOB MATCHES "^(pocket|mister|all)$")
        message(FATAL_ERROR "RP6502_RTL_JOB is pocket, mister or all, "
            "not '${RP6502_RTL_JOB}'")
    endif()
endif()

# rp6502_test_machine(<machine> <out>)
# Sets <out> to whether this tree builds the tests of <machine>, pocket or
# mister. Every tree but the rtl tree builds every test it has.
function(rp6502_test_machine machine out)
    if(NOT machine MATCHES "^(pocket|mister)$")
        message(FATAL_ERROR "a test's machine is pocket or mister, "
            "not '${machine}'")
    endif()
    if(NOT RP6502_TEST_TREE STREQUAL "rtl" OR RP6502_RTL_JOB STREQUAL "all"
        OR RP6502_RTL_JOB STREQUAL machine)
        set(${out} TRUE PARENT_SCOPE)
    else()
        set(${out} FALSE PARENT_SCOPE)
    endif()
endfunction()

include(${RP6502_ROOT}/submodules.cmake)
rp6502_submodule(vendor/utest SENTINEL utest.h
    WANTS "the test harness")

set(RP6502_UTEST_DIR ${RP6502_VENDOR}/utest)
set(RP6502_TESTS_DIR ${CMAKE_CURRENT_LIST_DIR})
set(RP6502_TEST_ROMS ${RP6502_TESTS_DIR}/roms)

set(ADVENTURE_ROM ${RP6502_TEST_ROMS}/adventure.rp6502)

if(WIN32)
    set(RP6502_TB_HOSTOS ${CMAKE_CURRENT_LIST_DIR}/bench/tb_hostos_win.c)
else()
    set(RP6502_TB_HOSTOS ${CMAKE_CURRENT_LIST_DIR}/bench/tb_hostos_posix.c)
endif()

set(RP6502_BENCH ${RP6502_TESTS_DIR}/bench)

include(${RP6502_SRC}/core/gen.cmake)
include(${RP6502_SRC}/core/log.cmake)
# SAVE:'s template, which the tests of osal/fat compile.
include(${RP6502_SRC}/osal/fat/fat.cmake)
rp6502_gen_c()

set(RP6502_TEST_ROM_DIR ${CMAKE_BINARY_DIR}/roms)
set(RP6502_TEST_CORPUS ${RP6502_TEST_ROM_DIR})

# The Python files of the tests import the assembler and the test runner
# from lib, which RP6502_PYTHON gives them.
set(RP6502_TEST_LIB ${RP6502_TESTS_DIR}/lib)

if(NOT TARGET rp6502_test_corpus)
    set(RP6502_CORPUS_GEN ${RP6502_TESTS_DIR}/cpu/vga/vidmodes.py)
    add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/roms.stamp
        COMMAND ${RP6502_PYTHON}
            ${RP6502_CORPUS_GEN} --out ${RP6502_TEST_CORPUS}
            --table ${RP6502_TESTS_DIR}/cpu/vga/fixtures.txt
            --emit-manifest ${RP6502_TEST_CORPUS}/manifest.txt
        COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/roms.stamp
        DEPENDS ${RP6502_CORPUS_GEN} ${RP6502_TESTS_DIR}/cpu/vga/fixtures.txt
            ${RP6502_PYTHON_LIBS}
        COMMENT "Generating the video-mode ROM corpus"
        VERBATIM)
    add_custom_target(rp6502_test_corpus DEPENDS ${CMAKE_BINARY_DIR}/roms.stamp)
endif()

# add_test cannot depend on a target and a script test has no executable of
# its own, so the ROMs are built as part of ALL.
if(NOT TARGET rp6502_test_roms)
    add_custom_target(rp6502_test_roms ALL)
    add_dependencies(rp6502_test_roms rp6502_test_corpus)
endif()

# rp6502_test_roms(<target> <file> <rom>...)
# Adds <target>, which runs the test file <file>, a path from tests/. The file
# writes each ROM <rom> and its .sym file into the ROM folder. The function
# sets <ROM>_ROM to the path of each ROM.
function(rp6502_test_roms target file)
    set(outputs)
    foreach(name IN LISTS ARGN)
        set(path ${RP6502_TEST_ROM_DIR}/${name}.rp6502)
        list(APPEND outputs ${path} ${RP6502_TEST_ROM_DIR}/${name}.sym)
        string(TOUPPER "${name}" var)
        string(MAKE_C_IDENTIFIER "${var}" var)
        set(${var}_ROM ${path} PARENT_SCOPE)
    endforeach()
    add_custom_command(OUTPUT ${outputs}
        COMMAND ${RP6502_PYTHON} ${RP6502_TESTS_DIR}/${file}
            --emit ${RP6502_TEST_ROM_DIR}
        DEPENDS ${RP6502_TESTS_DIR}/${file} ${RP6502_PYTHON_LIBS}
        COMMENT "Assembling the ROMs of ${file}"
        VERBATIM)
    add_custom_target(${target} DEPENDS ${outputs})
    add_dependencies(rp6502_test_roms ${target})
endfunction()

# rp6502_test_rom(<rom> <file> [<name>=<value>...])
# Assembles <file>, a path from tests/, into <rom>.rp6502 of the ROM folder,
# with its .sym file, for a test that takes a ROM. (An .asm test needs none:
# rp6502_add_script_test assembles it itself.) The values replace constants of
# the source. Sets <ROM>_ROM to the path, and adds the target <rom>_rom.
function(rp6502_test_rom name file)
    set(defines)
    foreach(define IN LISTS ARGN)
        list(APPEND defines -D "${define}")
    endforeach()
    set(out ${RP6502_TEST_ROM_DIR}/${name})
    file(MAKE_DIRECTORY ${RP6502_TEST_ROM_DIR})
    add_custom_command(OUTPUT ${out}.rp6502
        BYPRODUCTS ${out}.sym ${out}.lst
        COMMAND ${RP6502_PYTHON} ${RP6502_ROOT}/tools/rp6asm.py
            ${RP6502_TESTS_DIR}/${file} -o ${out}.rp6502 -l
            --depfile ${out}.d -I ${RP6502_TEST_LIB} ${defines}
        DEPENDS ${RP6502_TESTS_DIR}/${file} ${RP6502_ROOT}/tools/rp6asm.py
            ${RP6502_ROOT}/tools/rp6502.py
        DEPFILE ${out}.d
        COMMENT "Assembling ${file}"
        VERBATIM)
    add_custom_target(${name}_rom DEPENDS ${out}.rp6502)
    add_dependencies(rp6502_test_roms ${name}_rom)
    string(TOUPPER "${name}" var)
    string(MAKE_C_IDENTIFIER "${var}" var)
    set(${var}_ROM ${out}.rp6502 PARENT_SCOPE)
endfunction()

rp6502_test_rom(gamepad cpu/hid/gamepad.asm)
rp6502_test_roms(aud_roms cpu/aud/aud.py
    psg psg_pre opl opl_exit opl_init opl_spread opl_flat aud_counts bel_off
    opl_bel pcm pcm_rules pcm_order aud_sst)
rp6502_test_roms(dir_roms cpu/fs/dir.py dir)
rp6502_test_roms(execrel_roms cpu/fs/execrel.py execrel)
rp6502_test_roms(file_roms cpu/fs/file.py file)
rp6502_test_roms(filetest_roms filetest/filetest.py filetest)
rp6502_test_roms(savedrive_roms cpu/fs/savedrive.py savequiet savewrite saveread
    savecp)
rp6502_test_roms(keyboard_roms cpu/hid/keyboard.py keyboard)
rp6502_test_roms(pointer_roms cpu/hid/pointer.py mouse tablet console
    console_paced)
rp6502_test_roms(argv_roms cpu/ria/argv.py argv)
rp6502_test_roms(chain_roms cpu/ria/chain.py launcher child waiter waitlaunch)
rp6502_test_roms(clk_roms cpu/ria/clk.py clk)
rp6502_test_roms(seed_roms cpu/ria/seed.py seed)
rp6502_test_roms(fds_roms cpu/ria/fds.py fds fds_child)
rp6502_test_roms(stdio_roms cpu/ria/stdio.py stdio tty_pipe)
rp6502_test_roms(strftime_roms cpu/ria/strftime.py strftime)
rp6502_test_roms(tty_keys_roms cpu/ria/tty_keys.py tty_keys)
rp6502_test_roms(smooth_roms cpu/term/smooth.py
    smooth_full smooth_box smooth_snow smooth_split smooth_forty)
rp6502_test_roms(xreg_roms cpu/ria/xreg.py xreg exitop)
rp6502_test_roms(opirq_roms cpu/ria/opirq.py opirq)
rp6502_test_roms(codepage_roms rtl/vga/codepage.py
    codepage_boot codepage_kept)
rp6502_test_roms(storage_roms host/fpga/storage.py storage)
rp6502_test_roms(inputmap_roms host/fpga/inputmap.py inputmap)
rp6502_test_roms(probe_roms host/pocket/probe.py probe)
rp6502_test_roms(wakeclk_roms host/pocket/wakeclk.py wakeclk)
rp6502_test_roms(canvas_roms host/pocket/canvas.py canvas4 canvas6)
rp6502_test_roms(twice_roms host/pocket/twice.py twice)
rp6502_test_roms(sleepasset_roms host/pocket/sleepasset.py sleepasset)
rp6502_test_roms(sleepfile_roms host/pocket/sleepfile.py sleepfile sleepcp)
rp6502_test_roms(load_roms host/libretro/load.py
    load_argv load_save load_exec load_chdir)
rp6502_test_roms(savgrow_roms host/mister/savgrow.py savgrow)
rp6502_test_roms(timeteller_roms host/mister/timeteller.py timeteller)

# The emulator's machine as a test links it, with no LTO (emu.cmake).
if(TARGET emu_core)
    rp6502_emu_core_test()
endif()

# What every test executable links, compiled once for the tree:
# tb_version.c, the version it shows, the CRC, and tb_spawn.c, which runs
# another program. rp6502_bench_host, tb_seed.c, is the host's answers a
# test's machine asks for, for every test but one that links a machine's
# own (HOST). rp6502_bench_log sends the machine's log to stderr, for every
# test but one that takes the log itself (SINK). rp6502_bench_shard runs a shard of a
# utest executable's cases (tb_shard.h). Their objects go into each test
# whole, wherever on the link line what calls them is.
add_library(rp6502_bench OBJECT ${RP6502_BENCH}/tb_version.c
    ${RP6502_SRC}/core/sys/crc32.c ${RP6502_BENCH}/tb_spawn.c)
add_library(rp6502_bench_host OBJECT ${RP6502_BENCH}/tb_seed.c)
add_library(rp6502_bench_log OBJECT ${RP6502_BENCH}/tb_log.c)
add_library(rp6502_bench_shard OBJECT ${RP6502_BENCH}/tb_shard.c)
target_include_directories(rp6502_bench_shard PRIVATE ${RP6502_UTEST_DIR})
foreach(_lib rp6502_bench rp6502_bench_host rp6502_bench_log rp6502_bench_shard)
    if(COMMAND rp6502_msvc_dialect)
        rp6502_msvc_dialect(${_lib})
    endif()
    target_include_directories(${_lib} PRIVATE ${RP6502_BENCH} ${RP6502_SRC})
    rp6502_log_definitions(${_lib} PRIVATE)
endforeach()

# The machine under test, tests/bench/mut.h, as the emulator's machine:
# the sokol tree's suites, and tb_vga in the rtl tree, whose oracle is the
# emulator's C renderer, built only where a test links it. The rtl tree's
# verilated machine is mut_rtl (rp6502_add_machine_test's MUT).
if(TARGET emu_core_test)
    add_library(mut_emu STATIC EXCLUDE_FROM_ALL ${RP6502_BENCH}/mut_emu.c)
    target_include_directories(mut_emu PUBLIC ${RP6502_BENCH}
        PRIVATE ${RP6502_UTEST_DIR})
    target_link_libraries(mut_emu PUBLIC emu_core_test)
    if(COMMAND rp6502_msvc_dialect)
        rp6502_msvc_dialect(mut_emu)
    endif()
endif()

# What the bench is told about this tree: filetest_judge.h's FILETEST_JUDGE,
# the command, as C strings, that judges what filetest.rp6502 printed.
# After it come --machine, the machine whose table it is judged by, and the
# log (tests/filetest/README.md).
set(RP6502_BENCH_GEN ${CMAKE_BINARY_DIR}/bench)
set(_judge)
foreach(_arg IN LISTS RP6502_PYTHON ITEMS
        ${RP6502_TESTS_DIR}/filetest/run.py judge)
    string(REPLACE "\\" "\\\\" _arg "${_arg}")
    string(REPLACE "\"" "\\\"" _arg "${_arg}")
    list(APPEND _judge "\"${_arg}\"")
endforeach()
list(JOIN _judge ", " _judge)
file(CONFIGURE OUTPUT ${RP6502_BENCH_GEN}/filetest_judge.h
    CONTENT "/* Written by tests/rp6502_tests.cmake. */\n#define FILETEST_JUDGE ${_judge}\n")

# rp6502_add_script_test(NAME <name> COMMAND <file> [<arg>...]
#                        [NO_SAVE_FILE])
# Adds the test script.<name>. An .asm <file> is a program with its tests
# (rp6asm.py --test), and it or a .py <file> runs its test <name>. Any
# other <file> is an emulator script. Each <arg> goes to the emulator. The
# test runs as the SDK's rp6502_test() runs one (tools/rp6502.cmake): in a
# folder of its own, under that folder's lock, with --save-file save.sav
# there, deleted first, so SAVE: starts empty on every run. NO_SAVE_FILE
# leaves --save-file out, for a test of where the emulator puts a .sav.
function(rp6502_add_script_test)
    cmake_parse_arguments(PARSE_ARGV 0 S "NO_SAVE_FILE" "NAME" "COMMAND")
    if(NOT TARGET rp6502-emu)
        message(FATAL_ERROR
            "rp6502_add_script_test(NAME ${S_NAME}) drives the shipped binary.\n"
            "  Guard the call with if(TARGET rp6502-emu).")
    endif()
    if(NOT S_NAME OR NOT S_COMMAND OR S_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "rp6502_add_script_test(NAME <name> COMMAND <file> "
            "[<arg>...] [NO_SAVE_FILE])")
    endif()
    set(args "${S_COMMAND}")
    list(POP_FRONT args file)
    if(NOT IS_ABSOLUTE ${file})
        set(file ${CMAKE_CURRENT_LIST_DIR}/${file})
    endif()
    # A relative path in a script's shot command or in a program's file calls
    # resolves against the working directory, so each script test gets its own
    # directory and tests run by ctest --parallel do not overwrite each other's
    # files. The same directory holds the test's save.sav, SAVE:'s volume for
    # every ROM it runs, so no test writes a .sav beside the shared ROMs.
    set(_work ${CMAKE_CURRENT_BINARY_DIR}/script.${S_NAME})
    file(MAKE_DIRECTORY ${_work})
    set(_run ${CMAKE_COMMAND} -P ${RP6502_ROOT}/tools/rp6502.cmake -- test ${_work})
    set(_save)
    if(NOT S_NO_SAVE_FILE)
        set(_save --save-file ${_work}/save.sav)
    endif()

    file(RELATIVE_PATH _dir ${RP6502_TESTS_DIR} ${CMAKE_CURRENT_LIST_DIR})
    string(REPLACE "/" "." _dir "${_dir}")

    if(file MATCHES "\\.asm$")
        add_test(NAME script.${S_NAME}
            COMMAND ${_run} ${CMAKE_COMMAND} -E env
                RP6502_EMU=$<TARGET_FILE:rp6502-emu>
                ${RP6502_PYTHON} ${RP6502_ROOT}/tools/rp6asm.py ${file}
                --test ${S_NAME} -I ${RP6502_TEST_LIB} ${_save} ${args})
    elseif(file MATCHES "\\.py$")
        add_test(NAME script.${S_NAME}
            COMMAND ${_run} ${CMAKE_COMMAND} -E env
                RP6502_EMU=$<TARGET_FILE:rp6502-emu>
                RP6502_ROMS=${RP6502_TEST_ROM_DIR}
                ${RP6502_PYTHON} ${file} ${S_NAME} ${_save} ${args})
    else()
        add_test(NAME script.${S_NAME}
            COMMAND ${_run} $<TARGET_FILE:rp6502-emu> ${_save} --script ${file} ${args})
    endif()
    set_tests_properties(script.${S_NAME} PROPERTIES
        WORKING_DIRECTORY ${_work}
        LABELS "script;${_dir}")
endfunction()

# rp6502_add_test(<name> [SOURCES <file>...] [LIBS <lib>...] [INCLUDES <dir>...]
#                 [DEFS <def>...] [LABELS <label>...] [DEPENDS <target>...]
#                 [ROM <rom>] [SHARDS <n>] [JOBS <n>]
#                 [SINK] [HOST])
# Adds test_<name>, test_<name>.c unless SOURCES names its files, and one
# ctest entry, <name>, that runs it. SHARDS gives an executable whose cases
# each want a process of their own n entries, <name>-<i>of<n> (or <name>
# alone for 1), each of which runs every nth case in a process of its own
# (tests/bench/tb_shard.h). JOBS is an rtl executable that boots once and
# forks each case (tests/bench/tb_fork.h), n at a time, which its entry
# reserves n processors for. SINK leaves out
# rp6502_bench_log, for a test that takes the machine's log itself, and
# HOST rp6502_bench_host, for one that links a machine's own host. In the
# rtl tree, MACHINE (pocket, mister, or both for a sharded test, whose odd
# shards are the Pocket's and even ones the MiSTer's) says whose test it is
# when its folder's LABELS do not, and a test that is not this job's is not
# made (rp6502_test_machine).
function(rp6502_add_test name)
    cmake_parse_arguments(T "SINK;HOST" "ROM;SHARDS;MACHINE;JOBS"
        "SOURCES;LIBS;INCLUDES;DEFS;LABELS;DEPENDS" ${ARGN})

    # The machine of each entry, one for each shard.
    set(_machines)
    if(RP6502_TEST_TREE STREQUAL "rtl")
        get_property(_dir_labels DIRECTORY PROPERTY LABELS)
        foreach(_m pocket mister)
            if(_m IN_LIST _dir_labels)
                set(T_MACHINE ${_m})
            endif()
        endforeach()
        if(NOT T_MACHINE)
            message(FATAL_ERROR "test_${name}: an rtl test is the Pocket's "
                "or the MiSTer's (MACHINE)")
        endif()
        set(_count 1)
        if(T_SHARDS)
            set(_count ${T_SHARDS})
        endif()
        set(_any FALSE)
        foreach(_shard RANGE 1 ${_count})
            set(_m ${T_MACHINE})
            if(T_MACHINE STREQUAL "both")
                if(_count LESS 2)
                    message(FATAL_ERROR "test_${name}: a test both machines "
                        "share has its shards dealt to them, so it has two "
                        "or more")
                endif()
                math(EXPR _odd "${_shard} % 2")
                if(_odd)
                    set(_m pocket)
                else()
                    set(_m mister)
                endif()
            endif()
            # A shard another job runs is "-" here.
            rp6502_test_machine(${_m} _on)
            if(_on)
                set(_any TRUE)
            else()
                set(_m -)
            endif()
            list(APPEND _machines ${_m})
        endforeach()
        if(NOT _any)
            return()
        endif()
    endif()

    file(RELATIVE_PATH _dir ${RP6502_TESTS_DIR} ${CMAKE_CURRENT_LIST_DIR})
    string(REPLACE "/" "." _dir "${_dir}")
    if(NOT T_LABELS)
        set(T_LABELS c)
    endif()
    list(APPEND T_LABELS ${_dir})

    if(NOT T_SOURCES)
        set(T_SOURCES test_${name}.c)
    endif()

    add_executable(test_${name} ${T_SOURCES})
    target_link_libraries(test_${name} PRIVATE rp6502_bench rp6502_bench_shard)
    if(NOT T_SINK)
        target_link_libraries(test_${name} PRIVATE rp6502_bench_log)
    endif()
    if(NOT T_HOST)
        target_link_libraries(test_${name} PRIVATE rp6502_bench_host)
    endif()
    if(COMMAND rp6502_msvc_dialect)
        rp6502_msvc_dialect(test_${name})
    endif()
    target_include_directories(test_${name} PRIVATE ${RP6502_UTEST_DIR}
        ${RP6502_BENCH} ${RP6502_BENCH_GEN} ${RP6502_SRC} ${T_INCLUDES})

    if(T_LIBS)
        target_link_libraries(test_${name} PRIVATE ${T_LIBS})
    endif()
    if(T_JOBS)
        target_link_libraries(test_${name} PRIVATE rp6502_bench_fork)
    endif()
    list(APPEND T_DEFS TEST_SCRATCH="${CMAKE_CURRENT_BINARY_DIR}")
    if(T_ROM)
        if(NOT IS_ABSOLUTE ${T_ROM})
            set(T_ROM ${RP6502_TESTS_DIR}/${T_ROM})
        endif()
        list(APPEND T_DEFS TEST_FIXTURE="${T_ROM}")
    endif()
    if(T_DEFS)
        target_compile_definitions(test_${name} PRIVATE ${T_DEFS})
    endif()
    if(NOT "emu_core_test" IN_LIST T_LIBS AND NOT "${T_DEFS}" MATCHES "RP6502_LOG_LEVEL=")
        rp6502_log_definitions(test_${name} PRIVATE)
    endif()

    if(T_DEPENDS)
        add_dependencies(test_${name} ${T_DEPENDS})
    endif()

    if(T_JOBS)
        add_test(NAME ${name} COMMAND test_${name} --jobs=${T_JOBS})
        set_tests_properties(${name} PROPERTIES PROCESSORS ${T_JOBS})
        set(_entries ${name})
        if(_machines)
            set_tests_properties(${name} PROPERTIES LABELS "${_machines}")
        endif()
    elseif(NOT T_SHARDS)
        add_test(NAME ${name} COMMAND test_${name})
        set(_entries ${name})
        if(_machines)
            set_tests_properties(${name} PROPERTIES LABELS "${_machines}")
        endif()
    else()
        set(_entries)
        foreach(_shard RANGE 1 ${T_SHARDS})
            set(_entry ${name}-${_shard}of${T_SHARDS})
            if(T_SHARDS EQUAL 1)
                set(_entry ${name})
            endif()
            if(_machines)
                math(EXPR _at "${_shard} - 1")
                list(GET _machines ${_at} _m)
                if(_m STREQUAL "-")
                    continue()
                endif()
            endif()
            add_test(NAME ${_entry}
                COMMAND test_${name} --shard=${_shard}/${T_SHARDS})
            if(_machines)
                set_tests_properties(${_entry} PROPERTIES LABELS ${_m})
            endif()
            list(APPEND _entries ${_entry})
        endforeach()
        # The shard says what it ran. Without this, an executable whose
        # main() does not hand --shard over runs every case in every entry
        # and passes.
        set_tests_properties(${_entries} PROPERTIES PASS_REGULAR_EXPRESSION
            "\\[  SHARD   \\] [0-9]+ of [0-9]+: [1-9][0-9]* cases, 0 failed")
    endif()
    set_property(TEST ${_entries} APPEND PROPERTY LABELS ${T_LABELS})
endfunction()

# rp6502_add_mut_test(<name> SOURCES <file>... [DEFS <def>...]
#                     [DEPENDS <target>...]
#                     [RTL <reason> [RTL_MACHINE <machine>] [RTL_SHARDS <n>]])
# A test of tests/bench/mut.h's machine under test. The sokol tree runs it
# on the emulator's machine, mut_emu. The rtl tree runs it as well, on the
# Pocket's firmware on the verilated machine (mut_rtl), only when RTL names
# what only the fabric can fail; that build has MUT_RTL defined, and the
# RTL_ keywords are its entry's.
function(rp6502_add_mut_test name)
    cmake_parse_arguments(M ""
        "RTL;RTL_MACHINE;RTL_SHARDS"
        "SOURCES;DEFS;DEPENDS" ${ARGN})
    set(_args SOURCES ${M_SOURCES})
    if(M_DEPENDS)
        list(APPEND _args DEPENDS ${M_DEPENDS})
    endif()
    if(RP6502_TEST_TREE STREQUAL "sokol")
        if(M_DEFS)
            list(APPEND _args DEFS ${M_DEFS})
        endif()
        rp6502_add_test(${name} LIBS mut_emu ${_args})
    elseif(RP6502_TEST_TREE STREQUAL "rtl" AND M_RTL AND RP6502_SOFT_CPU)
        list(APPEND _args DEFS ${M_DEFS} MUT_RTL)
        foreach(kw MACHINE SHARDS)
            if(M_RTL_${kw})
                list(APPEND _args ${kw} ${M_RTL_${kw}})
            endif()
        endforeach()
        rp6502_add_machine_test(${name} FIRMWARE MUT ${_args})
    endif()
endfunction()
