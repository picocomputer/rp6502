# rp6502_osal_pico(<target>)
#
# fs.c is the file driver over littlefs, lfs.c, the RIA's flash, for the
# ROMs, and over osal/fat for everything else. SAVE: is osal/fat's volume,
# and sav.c is its backing, a .sav on a USB drive. The Pico keeps no paths on
# a heap, so osal/hold.c holds them.

include_guard(GLOBAL)

set(RP6502_OSAL_PICO ${CMAKE_CURRENT_LIST_DIR})
include(${RP6502_OSAL_PICO}/../fat/fat.cmake)

function(rp6502_osal_pico target)
    rp6502_osal_fat(${target})
    rp6502_osal_fat_save_volume(${target})
    target_sources(${target} PRIVATE
        ${RP6502_OSAL_PICO}/../hold.c
        ${RP6502_OSAL_PICO}/errmap.c
        ${RP6502_OSAL_PICO}/fs.c
        ${RP6502_OSAL_PICO}/lfs.c
        ${RP6502_OSAL_PICO}/os.c
        ${RP6502_OSAL_PICO}/sav.c)
endfunction()
