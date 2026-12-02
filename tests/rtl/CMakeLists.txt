cmake_minimum_required(VERSION 3.21)

project(rp6502-rtl C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(NOT CMAKE_GENERATOR STREQUAL "Ninja")
    message(FATAL_ERROR
        "This tree wants Ninja; ${CMAKE_GENERATOR} builds single-core.\n"
        "  rm -rf ${CMAKE_BINARY_DIR}\n"
        "  cmake -S ${CMAKE_CURRENT_LIST_DIR} -B ${CMAKE_BINARY_DIR} "
        "-G Ninja -DCMAKE_BUILD_TYPE=Release")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Verilator writes every C++ file of a model anew at each run, so a change
# to one module recompiles the whole model; ccache, where there is one,
# compiles only the files whose text changed.
find_program(RP6502_CCACHE ccache)
if(RP6502_CCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER ${RP6502_CCACHE})
    set(CMAKE_CXX_COMPILER_LAUNCHER ${RP6502_CCACHE})
endif()

include(${CMAKE_CURRENT_LIST_DIR}/../../src/core/build.cmake)

include(${RP6502_ROOT}/version.cmake)

find_package(verilator CONFIG REQUIRED
    HINTS $ENV{VERILATOR_ROOT} /usr/share/verilator)

# The machine's firmware tests boot the reference FPGA host's firmware,
# which tests/bench/tb_host.h models: the Pocket's. Every host's
# machine.cmake comes before rtl.cmake.
include(${RP6502_SRC}/host/pocket/machine.cmake)
include(${RP6502_SRC}/host/mister/machine.cmake)
# SAVE:'s template, which emu.cmake below compiles, joins the generators
# before rtl.cmake makes the generated targets.
include(${RP6502_SRC}/osal/fat/fat.cmake)
include(${RP6502_SRC}/core/rtl.cmake)
if(WIN32)
    message(FATAL_ERROR
        "the verilated machine needs a POSIX host; "
        "the C suites are in src/host/sokol's tree")
elseif(APPLE)
    set(RP6502_OSAL ${RP6502_SRC}/osal/macos)
else()
    set(RP6502_OSAL ${RP6502_SRC}/osal/linux)
endif()
# The desktop's machine in C, which test_fontstore holds the font store to.
# Nothing else here links it, so it is built only with that test.
include(${RP6502_SRC}/core/emu.cmake)
set_property(TARGET emu_core PROPERTY EXCLUDE_FROM_ALL ON)
# Nothing here ships, so nothing here links with LTO.
set_property(TARGET emu_core PROPERTY INTERPROCEDURAL_OPTIMIZATION OFF)
include(${RP6502_SRC}/osal/posix/posix.cmake)
rp6502_osal_posix(emu_core TRANSPORT aio)
target_sources(emu_core PRIVATE ${RP6502_OSAL}/os.c)

target_include_directories(emu_core PUBLIC ${RP6502_ROOT}/src/host/sokol)
# The desktop machine's, as its tests run it.
target_sources(emu_core PRIVATE ${RP6502_SRC}/core/hid/clip_utf8.c)

enable_testing()

# This tree builds the tests that need a model (tests/AGENTS.md).
set(RP6502_TEST_TREE rtl)
include(${RP6502_ROOT}/tests/rp6502_tests.cmake)

set(RP6502_SW_LOG ${RP6502_ROOT}/tests/bench/sw_log.c)
# The firmware's version is a test's, not the build's time, so a screen
# that shows it is the same every build.
set(RP6502_SW_VERSION ${RP6502_ROOT}/tests/bench/tb_version.c)
# The machine's tests boot the Pocket's firmware, whichever job runs them;
# the MiSTer's is only the MiSTer job's.
include(${RP6502_SRC}/host/pocket/sw.cmake)
rp6502_test_machine(mister _mister)
if(_mister)
    include(${RP6502_SRC}/host/mister/sw.cmake)
endif()

include(${CMAKE_CURRENT_LIST_DIR}/rp6502_verilate.cmake)

if(_mister)
    add_test(NAME w65c02_gen
        COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/core/wdc/cpu.py --report)
    set_tests_properties(w65c02_gen PROPERTIES LABELS "gate;rtl;mister")
endif()

# tests/cpu registers its simulator tests with the helpers that
# rp6502_verilate.cmake defines, so that file has to be included first.
add_subdirectory(${RP6502_ROOT}/tests/cpu cpu)

add_subdirectory(aud)
add_subdirectory(vga)
add_subdirectory(ria)
add_subdirectory(riscv)
add_subdirectory(wdc)
add_subdirectory(${RP6502_ROOT}/tests/host/fpga host/fpga)
add_subdirectory(${RP6502_ROOT}/tests/host/pocket host/pocket)
add_subdirectory(${RP6502_ROOT}/tests/host/mister host/mister)
