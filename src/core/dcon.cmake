include_guard(GLOBAL)

# The debug console, for the bench; see core/com/dcon.h. A firmware's
# release has none. The rings' sizes go into the block's header, where a
# tool reads them.
option(RP6502_CONSOLE_DEBUG "Put the console in a block of memory a debug tool reads and writes" OFF)
set(RP6502_CONSOLE_DEBUG_OUT 256 CACHE STRING
    "The debug console's output ring, in bytes, a multiple of 4")
set(RP6502_CONSOLE_DEBUG_IN 64 CACHE STRING
    "The debug console's input ring, in bytes, a multiple of 4")

# A ring holds one byte less than its size, every offset in the block is
# 4-aligned, and a ring of 1 GB at most keeps the block's 32-bit offsets
# whole.
function(rp6502_console_debug_check name)
    set(_size "${${name}}")
    if(NOT _size MATCHES "^[0-9]+$" OR _size LESS 8 OR _size GREATER 1073741824)
        message(FATAL_ERROR "${name}: '${_size}' is not a size from 8 to 1073741824")
    endif()
    math(EXPR _rem "${_size} % 4")
    if(NOT _rem EQUAL 0)
        message(FATAL_ERROR "${name}: '${_size}' is not a multiple of 4")
    endif()
endfunction()

# The debug console's sources and compile definitions, empty when
# RP6502_CONSOLE_DEBUG is off: for a firmware that is not a CMake target,
# such as the FPGA hosts' (src/host/fpga/sw.cmake).
function(rp6502_console_debug_parts sources definitions)
    set(_sources "")
    set(_defs "")
    if(RP6502_CONSOLE_DEBUG)
        rp6502_console_debug_check(RP6502_CONSOLE_DEBUG_OUT)
        rp6502_console_debug_check(RP6502_CONSOLE_DEBUG_IN)
        set(_sources ${RP6502_SRC}/core/com/dcon.c)
        set(_defs RP6502_CONSOLE_DEBUG=1
            RP6502_CONSOLE_DEBUG_OUT=${RP6502_CONSOLE_DEBUG_OUT}
            RP6502_CONSOLE_DEBUG_IN=${RP6502_CONSOLE_DEBUG_IN})
    endif()
    set(${sources} ${_sources} PARENT_SCOPE)
    set(${definitions} ${_defs} PARENT_SCOPE)
endfunction()

# Builds the debug console into TARGET, whose host gives it its block, when
# RP6502_CONSOLE_DEBUG is on.
function(rp6502_console_debug TARGET)
    rp6502_console_debug_parts(_sources _defs)
    if(_sources)
        target_sources(${TARGET} PRIVATE ${_sources})
        target_compile_definitions(${TARGET} PRIVATE ${_defs})
    endif()
endfunction()

# Builds the debug console into the emulators' core library, TARGET, always,
# with its definitions public so what links TARGET sees its API. No emulator
# gives it a block, so it is never attached and the console is as it would
# be without one; the core's tests give it theirs. The rings have the
# default sizes here, whatever a firmware's cache asks for.
function(rp6502_console_debug_library TARGET)
    set(RP6502_CONSOLE_DEBUG ON)
    set(RP6502_CONSOLE_DEBUG_OUT 256)
    set(RP6502_CONSOLE_DEBUG_IN 64)
    rp6502_console_debug_parts(_sources _defs)
    target_sources(${TARGET} PRIVATE ${_sources})
    target_compile_definitions(${TARGET} PUBLIC ${_defs})
endfunction()
