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
#
# rp6502_osal_fat_save(<target>) is SAVE: on a machine whose only FatFs volume
# it is, the desktop emulators, the web build and the libretro core: the
# drive, the block device and save.c, its diskio, with FatFs itself. FatFs's
# code page conversions are core/str/unicode.c's, in place of ffunicode.c, as
# on the Pico. The host adds the backing of sav.h, a file of its own.
function(rp6502_osal_fat_save target)
    rp6502_osal_fat(${target})
    set_source_files_properties(${RP6502_GEN}/sav_template.c PROPERTIES GENERATED TRUE)
    target_sources(${target} PRIVATE
        ${RP6502_OSAL_FAT}/sav.c
        ${RP6502_OSAL_FAT}/save.c
        ${RP6502_GEN}/sav_template.c
        ${RP6502_VENDOR}/fatfs/ff.c)
endfunction()
