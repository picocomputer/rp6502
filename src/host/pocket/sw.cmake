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
# .sav, which sw/sav.c keeps on the card, with FatFs as fatfs.cmake sets
# it.
include(${CMAKE_CURRENT_LIST_DIR}/fatfs.cmake)
set_source_files_properties(${RP6502_GEN}/sav_template.c PROPERTIES GENERATED TRUE)
rp6502_fpga_sw(HOST pocket DIR ${CMAKE_CURRENT_LIST_DIR}
    SOURCES ${_p}/apf.c ${_p}/sleep.c ${_p}/hid.c ${_p}/fs.c ${_p}/sav.c
        ${RP6502_SRC}/core/rom/nodrive.c
        ${RP6502_OSAL_FAT}/dir.c ${RP6502_OSAL_FAT}/errmap.c
        ${RP6502_OSAL_FAT}/fs.c ${RP6502_OSAL_FAT}/sav.c
        ${RP6502_OSAL_FAT}/save.c ${RP6502_OSAL_FAT}/save_disk.c
        ${RP6502_GEN}/sav_template.c ${RP6502_VENDOR}/fatfs/ff.c
        ${_link_src}
    DEFS ${_link_defs} ${RP6502_POCKET_FATFS_DEFINITIONS}
    INCLUDES ${RP6502_VENDOR}
    DEPENDS ${RP6502_GEN}/pocket_version.h ${RP6502_GEN}/sav_template.c)
