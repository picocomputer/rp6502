include(${RP6502_SRC}/host/fpga/sw.cmake)
set(_p ${CMAKE_CURRENT_LIST_DIR}/sw)

# The console on the link port, for the bench; see sw/link.h. The
# bitstream is the same either way, so turning it on rebuilds only the
# firmware. A release has none.
option(RP6502_LINK_CONSOLE "Put the Pocket's console on the link port" OFF)
set(_link_src "")
set(_link_defs "")
if(RP6502_LINK_CONSOLE)
    set(_link_src ${_p}/link.c ${_p}/link_frame.c ${_p}/link_apf.c
        ${_p}/link_apf_cmd.c)
    set(_link_defs RP6502_LINK_CONSOLE=1)
endif()

rp6502_fpga_sw(HOST pocket DIR ${CMAKE_CURRENT_LIST_DIR}
    SOURCES ${_p}/apf.c ${_p}/sleep.c ${_p}/hid.c ${_p}/fs.c
        ${_link_src}
    DEFS ${_link_defs}
    DEPENDS ${RP6502_GEN}/pocket_version.h)
