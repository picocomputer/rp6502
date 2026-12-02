# osal/fat, the FatFs drive that every machine with FatFs volumes shares,
# built for the host.

# SAVE:'s block device and osal/fat's drive over it, on a backing in RAM,
# beside a disk in RAM that f_mkfs formats to check the generated template.
set_source_files_properties(${RP6502_GEN}/sav_template.c PROPERTIES GENERATED TRUE)
rp6502_add_test(sav
    SOURCES test_sav.c
        ${RP6502_SRC}/osal/fat/sav.c ${RP6502_SRC}/osal/fat/fs.c
        ${RP6502_SRC}/osal/fat/dir.c ${RP6502_SRC}/osal/fat/errmap.c
        ${RP6502_SRC}/core/str/path.c ${RP6502_GEN}/sav_template.c
        ${RP6502_VENDOR}/fatfs/ff.c ${RP6502_VENDOR}/fatfs/ffunicode.c
    INCLUDES ${CMAKE_CURRENT_LIST_DIR}/stub ${RP6502_VENDOR}
    DEFS RP6502_EXFAT=0 RP6502_FF_VOLUMES=2 RP6502_FF_LOCK=17)
add_dependencies(test_sav rp6502_gen_c)

# FatFs's allocation policies, lowest-first and round-robin, on a disk in RAM
# of FatFs's one volume.
rp6502_add_test(fatfs_alloc
    SOURCES test_alloc.c
        ${RP6502_VENDOR}/fatfs/ff.c ${RP6502_VENDOR}/fatfs/ffunicode.c
    INCLUDES ${CMAKE_CURRENT_LIST_DIR}/stub ${RP6502_VENDOR}
    DEFS RP6502_EXFAT=0 RP6502_FF_VOLUMES=1 RP6502_FF_LOCK=17)
