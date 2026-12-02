set(RP6502_MACHINE_SOURCES
    ${RP6502_BENCH}/hazard3.vlt ${RP6502_BENCH}/machine.vlt
    ${RP6502_RTL_SOURCES})

# A trace of every model, for a look at the waves on this machine. CI never
# builds it. A bench that clocks a traced model writes the trace to the file
# that RP6502_RTL_TRACE names in the environment (tb_trace.h).
option(RP6502_RTL_TRACE "Build every model with --trace-fst" OFF)

# The Verilator runtime, compiled once for every model here. verilate()
# compiles it into each model's library, which made it a quarter of this
# tree's build. verilated_save.cpp serves the --savable models; a model that
# is not savable never reaches it, so it costs them nothing at link.
set(RP6502_VERILATOR_RUNTIME
    ${VERILATOR_ROOT}/include/verilated.cpp
    ${VERILATOR_ROOT}/include/verilated_dpi.cpp
    ${VERILATOR_ROOT}/include/verilated_threads.cpp
    ${VERILATOR_ROOT}/include/verilated_save.cpp)
if(RP6502_RTL_TRACE)
    list(APPEND RP6502_VERILATOR_RUNTIME
        ${VERILATOR_ROOT}/include/verilated_fst_c.cpp)
endif()
add_library(verilator_runtime STATIC ${RP6502_VERILATOR_RUNTIME})
target_include_directories(verilator_runtime PUBLIC
    ${VERILATOR_ROOT}/include ${VERILATOR_ROOT}/include/vltstd)
target_compile_definitions(verilator_runtime PRIVATE
    VM_COVERAGE=0 VM_SC=0 VM_TRACE=$<BOOL:${RP6502_RTL_TRACE}>
    VM_TRACE_VCD=0 VM_TRACE_FST=$<BOOL:${RP6502_RTL_TRACE}>)
target_link_libraries(verilator_runtime PUBLIC ${VERILATOR_MT_CFLAGS})
if(RP6502_RTL_TRACE)
    # FST is compressed.
    find_package(ZLIB REQUIRED)
    target_link_libraries(verilator_runtime PUBLIC ZLIB::ZLIB)
endif()

# A machine executable boots once and forks each case from it
# (tests/bench/tb_fork.h): rp6502_add_test's JOBS.
add_library(rp6502_bench_fork OBJECT ${RP6502_BENCH}/tb_fork.cpp)
target_include_directories(rp6502_bench_fork PRIVATE ${RP6502_UTEST_DIR})

# rp6502_model(<out> TOP <module> RTL <file>... [PREFIX <class>]
#              [ARGS <verilator arg>...] [INCLUDE_DIRS <dir>...]
#              [DEPENDS <target>...])
# Sets <out> to the static library of the model of TOP built from RTL, whose
# C++ class is PREFIX, V<TOP> unless it names another. A design is TOP, its
# RTL, its ARGS and its INCLUDE_DIRS, and each design is one model, built
# once however many tests link it: a second PREFIX for a design is an
# error, as is one PREFIX for two designs.
function(rp6502_model out)
    cmake_parse_arguments(V "" "TOP;PREFIX" "RTL;ARGS;INCLUDE_DIRS;DEPENDS" ${ARGN})
    if(NOT V_PREFIX)
        set(V_PREFIX V${V_TOP})
    endif()
    set(_target model_${V_PREFIX})
    set(${out} ${_target} PARENT_SCOPE)

    set(_key "${V_TOP}|${V_RTL}|${V_ARGS}|${V_INCLUDE_DIRS}")
    string(MD5 _design "${_key}")
    get_property(_named GLOBAL PROPERTY RP6502_MODEL_${_design})
    if(_named AND NOT _named STREQUAL V_PREFIX)
        message(FATAL_ERROR
            "${V_PREFIX} is the design ${_named} is; link ${_named}.\n"
            "  design: ${_key}")
    endif()
    if(TARGET ${_target})
        get_target_property(_was ${_target} RP6502_MODEL_KEY)
        if(NOT _was STREQUAL _key)
            message(FATAL_ERROR
                "${_target} was already built from a different design.\n"
                "  had: ${_was}\n"
                "  now: ${_key}")
        endif()
        return()
    endif()

    set_property(GLOBAL PROPERTY RP6502_MODEL_${_design} ${V_PREFIX})

    set(_trace)
    if(RP6502_RTL_TRACE)
        set(_trace TRACE_FST)
    endif()

    add_library(${_target} STATIC)
    set_target_properties(${_target} PROPERTIES RP6502_MODEL_KEY "${_key}")
    # The model's construction and its constant pools, which run once, are
    # compiled for speed of building rather than of running.
    verilate(${_target}
        SOURCES ${V_RTL}
        TOP_MODULE ${V_TOP}
        PREFIX ${V_PREFIX}
        ${_trace}
        INCLUDE_DIRS ${V_INCLUDE_DIRS}
        OPT_SLOW -O1
        VERILATOR_ARGS -Wall --assert -O3 ${V_ARGS})
    # The runtime verilate() added is verilator_runtime's.
    get_target_property(_sources ${_target} SOURCES)
    list(REMOVE_ITEM _sources ${RP6502_VERILATOR_RUNTIME})
    set_property(TARGET ${_target} PROPERTY SOURCES ${_sources})
    target_link_libraries(${_target} PUBLIC verilator_runtime)
    if(V_DEPENDS)
        add_dependencies(${_target} ${V_DEPENDS})
    endif()
endfunction()

# Each bench compiles the model's trace calls when the models have them.
function(rp6502_model_bench target)
    if(RP6502_RTL_TRACE)
        target_compile_definitions(${target} PRIVATE RP6502_RTL_TRACE=1)
    endif()
endfunction()

function(rp6502_add_module_test name)
    cmake_parse_arguments(U "" "TOP;PREFIX;TIMEOUT;SHARDS;MACHINE;JOBS"
        "RTL;SOURCES;INCLUDES;DEFS;LIBS;DEPENDS;ARGS" ${ARGN})
    if(NOT U_SOURCES)
        set(U_SOURCES test_${name}.cpp)
    endif()
    set(_args SOURCES ${U_SOURCES} LABELS sim module)
    foreach(kw INCLUDES DEFS LIBS TIMEOUT SHARDS MACHINE JOBS)
        if(U_${kw})
            list(APPEND _args ${kw} ${U_${kw}})
        endif()
    endforeach()
    rp6502_add_test(${name} ${_args})
    if(NOT TARGET test_${name})
        return()
    endif()
    if(U_DEPENDS)
        add_dependencies(test_${name} ${U_DEPENDS})
    endif()
    rp6502_model(_model
        TOP ${U_TOP}
        PREFIX ${U_PREFIX}
        RTL ${U_RTL}
        ARGS ${U_ARGS}
        DEPENDS ${U_DEPENDS})
    target_link_libraries(test_${name} PRIVATE ${_model})
    rp6502_model_bench(test_${name})
endfunction()

# mut_rtl: the machine under test, tests/bench/mut.h, as the verilated
# machine running the Pocket's firmware. Made with the first test that
# links it.
function(rp6502_mut_rtl)
    if(TARGET mut_rtl)
        return()
    endif()
    rp6502_model(_model
        TOP wiring
        RTL ${RP6502_MACHINE_SOURCES}
        ARGS ${RP6502_RTL_VERILATOR_ARGS}
        INCLUDE_DIRS ${RP6502_VENDOR}/hazard3/hdl
        DEPENDS rp6502_gen_assets)
    add_library(mut_rtl STATIC ${RP6502_BENCH}/mut_rtl.cpp)
    target_include_directories(mut_rtl PUBLIC ${RP6502_BENCH}
        PRIVATE ${RP6502_UTEST_DIR} ${RP6502_GEN} ${RP6502_SRC})
    target_compile_definitions(mut_rtl PRIVATE SW_BIN="${SW_BIN_POCKET}")
    target_link_libraries(mut_rtl PUBLIC ${_model})
    add_dependencies(mut_rtl sw_bin_pocket)
    rp6502_model_bench(mut_rtl)
endfunction()

# A FIRMWARE test boots HOST's firmware, the Pocket's unless it names
# another; the C macro SW_BIN is its path. A MUT test is written to
# tests/bench/mut.h and links mut_rtl, the Pocket's firmware on wiring.
# INCLUDES are the bench's own folders, after the shared ones.
function(rp6502_add_machine_test name)
    cmake_parse_arguments(M "FIRMWARE;SAVABLE;MUT"
        "TOP;PREFIX;TIMEOUT;HOST;SHARDS;MACHINE;JOBS"
        "SOURCES;DEFS;RTL;DEPENDS;INCLUDES"
        ${ARGN})
    if(NOT M_SOURCES)
        set(M_SOURCES test_${name}.cpp)
    endif()
    if(NOT M_TOP)
        set(M_TOP wiring)
    endif()

    set(_labels sim machine)
    if(M_FIRMWARE)
        list(APPEND _labels firmware)
    endif()
    set(_args SOURCES ${M_SOURCES} LABELS ${_labels}
        INCLUDES ${RP6502_BENCH} ${RP6502_GEN} ${RP6502_SRC} ${M_INCLUDES})
    foreach(kw SHARDS MACHINE JOBS)
        if(M_${kw})
            list(APPEND _args ${kw} ${M_${kw}})
        endif()
    endforeach()
    set(_deps ${M_DEPENDS})
    if(M_FIRMWARE)
        if(NOT M_HOST)
            set(M_HOST pocket)
        endif()
        string(TOUPPER ${M_HOST} _HOST)
        list(APPEND _args DEFS SW_BIN="${SW_BIN_${_HOST}}" ${M_DEFS})
        list(APPEND _deps sw_bin_${M_HOST})
    elseif(M_DEFS)
        list(APPEND _args DEFS ${M_DEFS})
    endif()
    if(M_TIMEOUT)
        list(APPEND _args TIMEOUT ${M_TIMEOUT})
    endif()
    rp6502_add_test(${name} ${_args})
    if(NOT TARGET test_${name})
        return()
    endif()
    if(_deps)
        add_dependencies(test_${name} ${_deps})
    endif()

    # A savable model can be written out and read back whole, which
    # tb_snap.h does to start a test from a machine that has booted.
    set(_savable)
    if(M_SAVABLE)
        set(_savable --savable)
    endif()
    rp6502_model(_model
        TOP ${M_TOP}
        PREFIX ${M_PREFIX}
        RTL ${RP6502_MACHINE_SOURCES} ${M_RTL}
        ARGS ${RP6502_RTL_VERILATOR_ARGS} ${_savable}
        INCLUDE_DIRS ${RP6502_VENDOR}/hazard3/hdl
        DEPENDS rp6502_gen_assets)
    target_link_libraries(test_${name} PRIVATE ${_model})
    rp6502_model_bench(test_${name})
    if(M_MUT)
        if(NOT M_TOP STREQUAL "wiring" OR NOT M_FIRMWARE
            OR NOT M_HOST STREQUAL "pocket")
            message(FATAL_ERROR "test_${name}: MUT is the Pocket's "
                "firmware on wiring")
        endif()
        rp6502_mut_rtl()
        target_link_libraries(test_${name} PRIVATE mut_rtl)
    endif()
endfunction()
