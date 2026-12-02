# rp6502_osal_fat(<target>)
#
# A drive on FatFs, which every machine with FatFs volumes shares: fs.c is the
# file calls of its STD row over one pool of FatFs files, and dir.c its
# directory calls. The machine brings FatFs and its own diskio.

include_guard(GLOBAL)

set(RP6502_OSAL_FAT ${CMAKE_CURRENT_LIST_DIR})

# The SAVE: volume's template, for sav.c, made at build time. A tree that
# includes this file before it makes its generated targets generates it.
include(${CMAKE_CURRENT_LIST_DIR}/../../core/gen.cmake)
rp6502_add_generator(${RP6502_OSAL_FAT}/sav.py)

set(RP6502_OSAL_FAT_SOURCES
    ${RP6502_OSAL_FAT}/dir.c
    ${RP6502_OSAL_FAT}/errmap.c
    ${RP6502_OSAL_FAT}/fs.c
)
function(rp6502_osal_fat target)
    target_sources(${target} PRIVATE ${RP6502_OSAL_FAT_SOURCES})
endfunction()

# rp6502_osal_fat_save_volume(<target>) is SAVE: beside any other FatFs
# volumes: sav.c, its block device, with ${RP6502_GEN}/sav_template.c, which
# sav.py generates, and save.c, SAVE:'s life and its row, which reach the
# volume by its name. The machine's diskio sends the SAVE volume to sav.c, and
# the host adds the backing of sav.h, a file of its own. The Pico adds this.
set(RP6502_OSAL_FAT_SAVE_VOLUME_SOURCES
    ${RP6502_OSAL_FAT}/sav.c
    ${RP6502_OSAL_FAT}/save.c
    ${RP6502_GEN}/sav_template.c
)
function(rp6502_osal_fat_save_volume target)
    set_source_files_properties(${RP6502_GEN}/sav_template.c PROPERTIES GENERATED TRUE)
    target_sources(${target} PRIVATE ${RP6502_OSAL_FAT_SAVE_VOLUME_SOURCES})
endfunction()

# FatFs on a machine whose only FatFs volume SAVE: is, the desktop
# emulators, the web build, the libretro core, the Pocket and the MiSTer, and
# on the tests built against their machine.h: no exFAT; one volume, SAVE; a
# lock for each of its eight files, its eight directories and the one
# fat_names_dir opens, which fs.c checks; and no f_mkfs, since there is no
# format command and SAVE: is formatted from its template.
set(RP6502_OSAL_FAT_SAVE_DEFINITIONS
    RP6502_EXFAT=0
    RP6502_FF_VOLUMES=1
    RP6502_FF_LOCK=17
    RP6502_FF_MKFS=0
)

# The units of SAVE: on such a machine: the drive, SAVE:'s volume above, and
# save_disk.c, the diskio that makes SAVE volume 0, with FatFs itself. FatFs's
# code page conversions are core/str/unicode.c's, in place of ffunicode.c, as
# on the Pico. rp6502_osal_fat_save adds them to a target, and
# rp6502_fpga_sw adds them to the FPGA hosts' firmware, which one command
# builds.
set(RP6502_OSAL_FAT_SAVE_SOURCES
    ${RP6502_OSAL_FAT_SOURCES}
    ${RP6502_OSAL_FAT_SAVE_VOLUME_SOURCES}
    ${RP6502_OSAL_FAT}/save_disk.c
    ${RP6502_VENDOR}/fatfs/ff.c
)

# rp6502_osal_fat_save(<target>) is SAVE: on a machine whose only FatFs volume
# it is: the units and the FatFs settings above, which the target's users
# share.
function(rp6502_osal_fat_save target)
    set_source_files_properties(${RP6502_GEN}/sav_template.c PROPERTIES GENERATED TRUE)
    target_sources(${target} PRIVATE ${RP6502_OSAL_FAT_SAVE_SOURCES})
    target_compile_definitions(${target} PUBLIC ${RP6502_OSAL_FAT_SAVE_DEFINITIONS})
endfunction()
