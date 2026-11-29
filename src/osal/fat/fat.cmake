# rp6502_osal_fat(<target>)
#
# A drive on FatFs, which every machine with FatFs volumes shares: fs.c is the
# file calls of its STD row over one pool of FatFs files, and dir.c its
# directory calls. The machine brings FatFs and its own diskio.

include_guard(GLOBAL)

set(RP6502_OSAL_FAT ${CMAKE_CURRENT_LIST_DIR})

function(rp6502_osal_fat target)
    target_sources(${target} PRIVATE
        ${RP6502_OSAL_FAT}/dir.c
        ${RP6502_OSAL_FAT}/errmap.c
        ${RP6502_OSAL_FAT}/fs.c)
endfunction()

# sav.c is SAVE:'s block device, with ${RP6502_GEN}/sav_template.c, which
# sav.py generates. A machine that has SAVE: as a volume adds both.
