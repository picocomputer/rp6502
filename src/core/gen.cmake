include_guard(GLOBAL)

include(${CMAKE_CURRENT_LIST_DIR}/build.cmake)

# Every generator takes the command line of generate() in build.py, so a new
# one only needs adding here.
set(RP6502_GENERATORS
    aud/opl.py
    aud/psg.py
    aud/rsmp.py
    hid/layout.py
    str/unicode.py
    term/color.py
    term/font.py
    vga/mode/mode6.py
    wdc/cpu.py)
list(TRANSFORM RP6502_GENERATORS PREPEND ${CMAKE_CURRENT_LIST_DIR}/)
# The soft CPU's memory, the cache's package and what the FPGA hosts'
# firmware and benches state of it.
list(APPEND RP6502_GENERATORS ${RP6502_SRC}/host/fpga/gen/version.py)

# A generator outside core joins the list before anything makes the targets.
function(rp6502_add_generator gen)
    if(TARGET rp6502_gen_c OR TARGET rp6502_gen_assets)
        message(FATAL_ERROR "${gen} came after the generated targets were "
            "made; register every generator before including rtl.cmake, "
            "emu.cmake, rp6502_tests.cmake or a host's sw.cmake")
    endif()
    set(RP6502_GENERATORS ${RP6502_GENERATORS} ${gen} PARENT_SCOPE)
endfunction()

include(${RP6502_ROOT}/submodules.cmake)

# The C files, made at build time.
set(RP6502_GEN ${CMAKE_BINARY_DIR}/gen)
# The SystemVerilog packages.
set(RP6502_ASSETS ${CMAKE_BINARY_DIR}/assets)

# Sets ins to the files gen reads and outs to the names of the files of
# kind it writes.
function(rp6502_gen_list gen kind ins outs)
    get_property(lines GLOBAL PROPERTY RP6502_GEN_LIST_${gen})
    if(NOT lines)
        execute_process(COMMAND ${RP6502_PYTHON} ${gen} --list
            OUTPUT_VARIABLE lines RESULT_VARIABLE rc)
        if(rc)
            message(FATAL_ERROR "${gen} --list failed")
        endif()
        string(STRIP "${lines}" lines)
        string(REGEX REPLACE "\r?\n" ";" lines "${lines}")
        set_property(GLOBAL PROPERTY RP6502_GEN_LIST_${gen} "${lines}")
        # The list is the generator's and build.py's generate(); the
        # libraries the other scripts import change no list, and the build
        # rules below depend on them.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            ${gen} ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/build.py)
    endif()
    set(i)
    set(o)
    foreach(line IN LISTS lines)
        if(line MATCHES "^in (.+)$")
            list(APPEND i ${RP6502_ROOT}/${CMAKE_MATCH_1})
        elseif(line MATCHES "^${kind} (.+)$")
            list(APPEND o ${CMAKE_MATCH_1})
        endif()
    endforeach()
    set(${ins} ${i} PARENT_SCOPE)
    set(${outs} ${o} PARENT_SCOPE)
endfunction()

# Adds the target rp6502_gen_c, which writes the C files into RP6502_GEN.
function(rp6502_gen_c)
    if(TARGET rp6502_gen_c)
        return()
    endif()
    file(MAKE_DIRECTORY ${RP6502_GEN})
    set(all)
    foreach(gen IN LISTS RP6502_GENERATORS)
        rp6502_gen_list(${gen} c ins names)
        if(NOT names)
            continue()
        endif()
        set(outs ${names})
        list(TRANSFORM outs PREPEND ${RP6502_GEN}/)
        list(JOIN names " " text)
        add_custom_command(OUTPUT ${outs}
            COMMAND ${RP6502_PYTHON} ${gen} --c ${RP6502_GEN}
            DEPENDS ${gen} ${RP6502_PYTHON_LIBS} ${ins}
            COMMENT "Generating ${text}"
            VERBATIM)
        list(APPEND all ${outs})
    endforeach()
    add_custom_target(rp6502_gen_c DEPENDS ${all})
endfunction()

# Adds the target rp6502_gen_assets, which writes the SystemVerilog packages
# into RP6502_ASSETS.
#
# verilate() runs Verilator over its sources when CMake configures, so a
# missing output is generated at configure time as well as by the build rule.
# The generator runs at configure time only when an output is missing,
# because each run gives its outputs new timestamps and the Pocket fit
# depends on the generated packages, so the fit would run again after every
# configure.
function(rp6502_gen_assets)
    if(TARGET rp6502_gen_assets)
        return()
    endif()
    rp6502_submodule(vendor/chips SENTINEL codegen/w65c02_gen.py
        WANTS "the w65c02 decode table generator")
    file(MAKE_DIRECTORY ${RP6502_ASSETS})
    set(all)
    foreach(gen IN LISTS RP6502_GENERATORS)
        rp6502_gen_list(${gen} sv ins names)
        if(NOT names)
            continue()
        endif()
        set(args --sv ${RP6502_ASSETS})
        set(outs ${names})
        list(TRANSFORM outs PREPEND ${RP6502_ASSETS}/)
        set(absent FALSE)
        foreach(out IN LISTS outs)
            if(NOT EXISTS ${out})
                set(absent TRUE)
            endif()
        endforeach()
        if(absent)
            execute_process(COMMAND ${RP6502_PYTHON} ${gen} ${args}
                RESULT_VARIABLE rc)
            if(rc)
                message(FATAL_ERROR "${gen} failed")
            endif()
        endif()
        list(JOIN names " " text)
        add_custom_command(OUTPUT ${outs}
            COMMAND ${RP6502_PYTHON} ${gen} ${args}
            DEPENDS ${gen} ${RP6502_PYTHON_LIBS} ${ins}
            COMMENT "Generating ${text}"
            VERBATIM)
        list(APPEND all ${outs})
    endforeach()
    add_custom_target(rp6502_gen_assets ALL DEPENDS ${all})
endfunction()
