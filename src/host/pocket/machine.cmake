include_guard(GLOBAL)

include(${CMAKE_CURRENT_LIST_DIR}/../fpga/fpga.cmake)

set(RP6502_POCKET_CORE ${CMAKE_CURRENT_LIST_DIR}/core)
# credits.txt is copied into the package by stamp_core_json.cmake, which
# lists no inputs of its own, so an edit to it reconfigures, and the
# package step follows every configure.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_LIST_DIR}/credits.txt)

# gen/version.py joins core's generators before rtl.cmake makes the
# packages, so its header and its package are made with theirs.
include(${RP6502_SRC}/core/gen.cmake)
rp6502_add_generator(${CMAKE_CURRENT_LIST_DIR}/gen/version.py)
# SAVE:'s template, osal/fat/sav.py, which the firmware's SAVE: volume
# formats from, joins the generators too.
include(${RP6502_SRC}/osal/fat/fat.cmake)
