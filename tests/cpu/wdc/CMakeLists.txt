# In the rtl tree the 6502 and the 6522 are the MiSTer job's
# (RP6502_RTL_JOB), and the other job fetches none of their references.
rp6502_test_machine(mister _wdc)
if(NOT _wdc)
    return()
endif()

set(CPU_INCLUDES ${CMAKE_CURRENT_LIST_DIR} ${RP6502_VENDOR})

function(rp6502_add_cpu_test name)
    cmake_parse_arguments(P "" "" "SOURCES;DEFS" ${ARGN})
    if(RP6502_TEST_TREE STREQUAL "rtl")
        rp6502_add_module_test(${name} MACHINE mister
            TOP cpu
            RTL ${RP6502_ASSETS}/cpu_rom_pkg.sv ${RP6502_SRC}/core/wdc/cpu.sv
            SOURCES ${P_SOURCES} cpu_dut_rtl.cpp rtl_dut.cpp
            INCLUDES ${CPU_INCLUDES}
            DEFS ${P_DEFS}
            DEPENDS rp6502_gen_assets
            TIMEOUT 900)
    elseif(RP6502_TEST_TREE STREQUAL "sokol")
        rp6502_add_test(${name}
            SOURCES ${P_SOURCES} cpu_dut_chips.c chips_dut.c
            INCLUDES ${CPU_INCLUDES}
            DEFS ${P_DEFS}
            TIMEOUT 300)
    endif()
endfunction()

function(rp6502_add_via_test name)
    cmake_parse_arguments(P "" "" "SOURCES;DEFS" ${ARGN})
    if(RP6502_TEST_TREE STREQUAL "rtl")
        rp6502_add_module_test(${name} MACHINE mister
            TOP via
            RTL ${RP6502_SRC}/core/wdc/via.sv
            SOURCES ${P_SOURCES} via_rtl.cpp
            INCLUDES ${CPU_INCLUDES}
            DEFS ${P_DEFS}
            TIMEOUT 300)
    elseif(RP6502_TEST_TREE STREQUAL "sokol")
        rp6502_add_test(${name}
            SOURCES ${P_SOURCES} via_chips.c
            INCLUDES ${CPU_INCLUDES}
            DEFS ${P_DEFS}
            TIMEOUT 300)
    endif()
endfunction()

rp6502_submodule(vendor/65x02 SENTINEL wdc65c02/v1/00.json
    SPARSE wdc65c02/v1 TARGET vectors-download OPTIONAL
    WANTS "per-cycle conformance" RESULT RP6502_HAVE_SSTESTS)
set(SSTESTS ${RP6502_ROOT}/vendor/65x02/wdc65c02/v1)
set(SSVEC_COUNT 100 CACHE STRING "SingleStepTests cases per opcode")

if(RP6502_HAVE_SSTESTS)
    set(VECTORS ${CMAKE_CURRENT_BINARY_DIR}/wdc65c02.vec)
    add_custom_command(OUTPUT ${VECTORS}
        COMMAND ${RP6502_PYTHON}
            ${CMAKE_CURRENT_LIST_DIR}/ssvec.py
            --src ${SSTESTS} --out ${VECTORS} --count ${SSVEC_COUNT}
        DEPENDS ${CMAKE_CURRENT_LIST_DIR}/ssvec.py ${RP6502_PYTHON_LIBS}
        COMMENT "Encoding SingleStepTests vectors (${SSVEC_COUNT}/opcode)"
        VERBATIM)
    add_custom_target(cpu_vectors DEPENDS ${VECTORS})

    rp6502_add_cpu_test(vectors
        SOURCES test_vectors.c vec.c
        DEFS VECTORS="${VECTORS}")
    add_dependencies(test_vectors cpu_vectors)
else()
    message(WARNING "SingleStepTests corpus absent — per-cycle conformance"
        " skipped.")
endif()

rp6502_submodule(vendor/6502_65C02_functional_tests
    SENTINEL bin_files/6502_functional_test.bin
    WANTS "the functional soak" OPTIONAL RESULT RP6502_HAVE_KLAUS)
set(KLAUS ${RP6502_ROOT}/vendor/6502_65C02_functional_tests/bin_files)

if(RP6502_HAVE_KLAUS)
    rp6502_add_cpu_test(klaus
        SOURCES test_klaus.c klaus.c
        DEFS
            KLAUS_6502="${KLAUS}/6502_functional_test.bin"
            KLAUS_65C02="${KLAUS}/65C02_extended_opcodes_test.bin")
else()
    message(WARNING "Klaus Dormann images absent — functional soak skipped.")
endif()

if(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(w65c02_chips
        SOURCES test_w65c02_chips.c lockstep_scen.c chips_dut.c
        INCLUDES ${CPU_INCLUDES}
        DEFS W65C02_GOLDEN="${CMAKE_CURRENT_LIST_DIR}/w65c02_golden.txt")
endif()

rp6502_add_via_test(via
    SOURCES test_via.c via_scen.c
    DEFS VIA_GOLDEN="${CMAKE_CURRENT_LIST_DIR}/via_golden.txt")
