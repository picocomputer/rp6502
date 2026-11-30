include(${RP6502_SRC}/host/fpga/sw.cmake)
set(_m ${CMAKE_CURRENT_LIST_DIR}/sw)
rp6502_fpga_sw(HOST mister DIR ${CMAKE_CURRENT_LIST_DIR}
    SOURCES ${_m}/uart.c ${_m}/hid.c ${_m}/hps.c ${_m}/fs.c
        ${RP6502_SRC}/core/hid/ps2.c ${RP6502_SRC}/core/rom/nodrive.c
        ${RP6502_SRC}/host/fpga/sw/drive.c ${RP6502_SRC}/core/api/save.c
    DEPENDS ${RP6502_GEN}/mister_version.h)
