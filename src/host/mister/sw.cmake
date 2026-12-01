include(${RP6502_SRC}/host/fpga/sw.cmake)
include(${RP6502_SRC}/core/dcon.cmake)

# rp6502_mister_sw(<host> [CONSOLE_DEBUG])
#
# Builds the MiSTer's firmware as rp6502_fpga_sw's <host>, with the debug
# console in the DDR3 (sw/ddrcon.h) when RP6502_CONSOLE_DEBUG is on, or
# always with CONSOLE_DEBUG, as the tests' own firmware has it. The
# bitstream is the same either way. It sets SW_BIN_<HOST> and
# RP6502_SOFT_CPU in the caller's scope, as rp6502_fpga_sw does. SAVE: is
# the MiSTer's only drive, osal/fat's FatFs volume in the ROM's .sav, which
# sw/sav.c keeps on hps_io's SD slot 0.
function(rp6502_mister_sw host)
    cmake_parse_arguments(PARSE_ARGV 1 M "CONSOLE_DEBUG" "" "")
    set(_m ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/sw)
    if(M_CONSOLE_DEBUG)
        set(RP6502_CONSOLE_DEBUG ON)
    endif()
    rp6502_console_debug_parts(_dcon_src _dcon_defs)
    if(_dcon_src)
        list(APPEND _dcon_src ${_m}/ddrcon.c)
    endif()
    rp6502_fpga_sw(HOST ${host} DIR ${CMAKE_CURRENT_FUNCTION_LIST_DIR}
        SOURCES ${_m}/uart.c ${_m}/hid.c ${_m}/hps.c ${_m}/fs.c ${_m}/sav.c ${_m}/ss.c
            ${_m}/welcome.c ${RP6502_SRC}/core/hid/ps2.c ${RP6502_SRC}/core/rom/nodrive.c
            ${_dcon_src}
        DEFS ${_dcon_defs} "RP6502_NAME=\"Picocomputer 6502\""
        DEPENDS ${RP6502_GEN}/mister_version.h)
    string(TOUPPER ${host} _HOST)
    set(SW_BIN_${_HOST} ${SW_BIN_${_HOST}} PARENT_SCOPE)
    set(RP6502_SOFT_CPU ${RP6502_SOFT_CPU} PARENT_SCOPE)
endfunction()

# The release's boot.rom.
rp6502_mister_sw(mister)
