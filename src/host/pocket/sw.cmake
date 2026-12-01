include(${RP6502_SRC}/host/fpga/sw.cmake)
set(_p ${CMAKE_CURRENT_LIST_DIR}/sw)

# The debug console on the link port, with the APF file monitor beside it,
# for the bench; see sw/link.h and src/core/dcon.cmake. The bitstream is the
# same either way, so turning it on rebuilds only the firmware. A release
# has none.
include(${RP6502_SRC}/core/dcon.cmake)
rp6502_console_debug_parts(_link_src _link_defs)
if(_link_src)
    list(APPEND _link_src ${_p}/link.c ${RP6502_SRC}/core/com/dcon_link.c
        ${RP6502_SRC}/core/com/link_frame.c
        ${_p}/link_apf.c ${_p}/link_apf_cmd.c)
endif()

# SAVE: is the Pocket's only drive, osal/fat's FatFs volume in the ROM's
# .sav, which sw/sav.c keeps on the card.
rp6502_fpga_sw(HOST pocket DIR ${CMAKE_CURRENT_LIST_DIR}
    SOURCES ${_p}/apf.c ${_p}/sleep.c ${_p}/hid.c ${_p}/fs.c ${_p}/sav.c
        ${RP6502_SRC}/core/rom/nodrive.c ${_link_src}
    DEFS ${_link_defs}
    DEPENDS ${RP6502_GEN}/pocket_version.h)
