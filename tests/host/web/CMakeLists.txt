# The web player's half of SAVE:, built by Emscripten and run under Node:
# osal/emscripten/sav.c and the sectors the page keeps (src/host/web/sav.js)
# under the SAVE: row, with and without the page's db setting.

include(${RP6502_ROOT}/submodules.cmake)
rp6502_submodule(vendor/utest SENTINEL utest.h
    WANTS "the web player's tests")

rp6502_emu_core_test()
add_executable(test_websav test_websav.c)
set_property(TARGET test_websav PROPERTY INTERPROCEDURAL_OPTIMIZATION OFF)
target_include_directories(test_websav PRIVATE ${RP6502_VENDOR}/utest)
target_link_libraries(test_websav PRIVATE emu_core_test)
target_link_options(test_websav PRIVATE
    "SHELL:--pre-js ${RP6502_SRC}/host/web/sav.js"
    "SHELL:--pre-js ${CMAKE_CURRENT_LIST_DIR}/websav_pre.js")
set_property(TARGET test_websav APPEND PROPERTY LINK_DEPENDS
    ${RP6502_SRC}/host/web/sav.js ${CMAKE_CURRENT_LIST_DIR}/websav_pre.js)
add_test(NAME websav COMMAND test_websav)
