include(${RP6502_SRC}/host/fpga/sw.cmake)
set(_m ${CMAKE_CURRENT_LIST_DIR}/sw)

# SAVE: is the MiSTer's only drive, osal/fat's FatFs volume in the ROM's
# .sav, which sw/sav.c keeps on hps_io's SD slot 0, with FatFs as
# fatfs.cmake sets it.
include(${CMAKE_CURRENT_LIST_DIR}/fatfs.cmake)
set_source_files_properties(${RP6502_GEN}/sav_template.c PROPERTIES GENERATED TRUE)
rp6502_fpga_sw(HOST mister DIR ${CMAKE_CURRENT_LIST_DIR}
    SOURCES ${_m}/uart.c ${_m}/hid.c ${_m}/hps.c ${_m}/fs.c ${_m}/sav.c ${_m}/ss.c
        ${_m}/welcome.c ${RP6502_SRC}/core/hid/ps2.c ${RP6502_SRC}/core/rom/nodrive.c
        ${RP6502_OSAL_FAT}/dir.c ${RP6502_OSAL_FAT}/errmap.c
        ${RP6502_OSAL_FAT}/fs.c ${RP6502_OSAL_FAT}/sav.c
        ${RP6502_OSAL_FAT}/save.c ${RP6502_OSAL_FAT}/save_disk.c
        ${RP6502_GEN}/sav_template.c ${RP6502_VENDOR}/fatfs/ff.c
    DEFS ${RP6502_MISTER_FATFS_DEFINITIONS} "RP6502_NAME=\"Picocomputer 6502\""
    INCLUDES ${RP6502_VENDOR}
    DEPENDS ${RP6502_GEN}/mister_version.h ${RP6502_GEN}/sav_template.c)
