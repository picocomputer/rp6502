# rp6502_osal_pico(<target>)
#
# fs.c is the file driver over littlefs, lfs.c, the RIA's flash, for the
# ROMs, and over osal/fat for everything else.

include_guard(GLOBAL)

set(RP6502_OSAL_PICO ${CMAKE_CURRENT_LIST_DIR})
include(${RP6502_OSAL_PICO}/../fat/fat.cmake)

function(rp6502_osal_pico target)
    rp6502_osal_fat(${target})
    target_sources(${target} PRIVATE
        ${RP6502_OSAL_PICO}/dir.c
        ${RP6502_OSAL_PICO}/errmap.c
        ${RP6502_OSAL_PICO}/fs.c
        ${RP6502_OSAL_PICO}/lfs.c
        ${RP6502_OSAL_PICO}/os.c)
endfunction()
