# The emulator in a browser, and the web bundle it assembles.
#
# `cmake -S src/host/web -B build/web` is the whole invocation, because
# emsdk_toolchain.cmake beside this file is named below and installs Emscripten
# the first time. It has to be set before project(), which is what reads
# CMAKE_TOOLCHAIN_FILE; a -D on the command line still wins.

cmake_minimum_required(VERSION 3.21)

include(${CMAKE_CURRENT_LIST_DIR}/../../core/build.cmake)

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE ${CMAKE_CURRENT_LIST_DIR}/emsdk_toolchain.cmake)
endif()

project(rp6502-emu-web C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# First: version.cmake takes RP6502_CI out of the cache, so nothing may read
# it earlier.
include(${RP6502_ROOT}/version.cmake)

set(RP6502_OSAL ${RP6502_SRC}/osal/emscripten)
include(${RP6502_SRC}/core/emu.cmake)
# The web build is the sokol machine in a browser, so it takes the drivers.h
# and machine.h beside that machine rather than copies that could drift from
# them. Its own machine.h, found first, changes only what a page is not: it
# has no drive of the host's, so SAVE: is its only drive, and no EXEC.
target_include_directories(emu_core BEFORE PUBLIC ${CMAKE_CURRENT_LIST_DIR})
target_include_directories(emu_core PUBLIC ${RP6502_SRC}/host/sokol)
# The browser has no <aio.h>, so the file driver, which loads the ROM from
# the page's /roms, takes the synchronous transport. SAVE:'s .sav is the
# sectors the page keeps in IndexedDB with the db setting (sav.c, sav.js).
include(${RP6502_SRC}/osal/posix/posix.cmake)
rp6502_osal_posix(emu_core TRANSPORT sync NO_SAV)
target_sources(emu_core PRIVATE ${RP6502_OSAL}/os.c ${RP6502_OSAL}/sav.c)
# The web page's clipboard is its own (app/clip.c).
target_sources(emu_core PRIVATE ${RP6502_SRC}/core/hid/clip_utf8.c)
# console.c is named here rather than by posix.cmake because it installs
# process-wide signal handlers, which a machine that is a guest in someone
# else's process must not do.
target_sources(emu_core PRIVATE ${RP6502_SRC}/osal/posix/console.c)


include(${RP6502_SRC}/host/sokol/sokol.cmake)

add_executable(rp6502-emu
    ${RP6502_EMU_APP}
    ${RP6502_SRC}/host/sokol/cli/main.c
    ${RP6502_SRC}/host/sokol/cli/streams.c
    ${RP6502_SRC}/host/sokol/cli/console.c
    ${RP6502_SRC}/host/sokol/cli/log.c
    ${CMAKE_CURRENT_LIST_DIR}/webapi.c
    ${RP6502_EMU_WINDOW}
    ${RP6502_SRC}/host/sokol/app/gamepad.c
    ${CMAKE_CURRENT_LIST_DIR}/audio.c
    ${CMAKE_CURRENT_LIST_DIR}/link.c
    ${CMAKE_CURRENT_LIST_DIR}/entry.c)
target_link_libraries(rp6502-emu PRIVATE emu_core)
set_property(TARGET rp6502-emu PROPERTY INTERPROCEDURAL_OPTIMIZATION ${RP6502_EMU_IPO})
target_compile_definitions(rp6502-emu PRIVATE SOKOL_NO_ENTRY SOKOL_GLES3 RP6502_PAD_HOST)

# A browser that backs growable wasm memory with a resizable ArrayBuffer may
# still reject a resizable view at TextDecoder or WebGL, so the classic heap
# is kept and every handoff to a browser API works everywhere.
# MODULARIZE makes rp6502.js a factory that runs once for each player on a
# page. ABORT_ON_WASM_EXCEPTIONS turns a trap into an abort of one instance
# instead of an exception on the page. The function that player-pre.js opens
# takes define, module and exports as parameters, which are undefined, so the
# UMD export does not register rp6502.js with a RequireJS loader on the page.
target_link_options(rp6502-emu PRIVATE
    "-sUSE_WEBGL2=1"
    "-sENVIRONMENT=web,worker"
    "-sALLOW_MEMORY_GROWTH=1"
    "-sGROWABLE_ARRAYBUFFERS=0"
    "-sSTACK_SIZE=512KB"
    "-sFORCE_FILESYSTEM=1"
    "-sMODULARIZE=1"
    "-sEXPORT_NAME=rp6502"
    "-sABORT_ON_WASM_EXCEPTIONS=1"
    "-sEXPORTED_RUNTIME_METHODS=FS,addRunDependency,removeRunDependency"
    "SHELL:--pre-js ${CMAKE_CURRENT_LIST_DIR}/sav.js"
    "SHELL:--pre-js ${CMAKE_CURRENT_LIST_DIR}/credits.js"
    "SHELL:--pre-js ${CMAKE_CURRENT_LIST_DIR}/page.js"
    "SHELL:--extern-pre-js ${CMAKE_CURRENT_LIST_DIR}/player-pre.js"
    "SHELL:--extern-post-js ${CMAKE_CURRENT_LIST_DIR}/player.js")
set_property(TARGET rp6502-emu APPEND PROPERTY LINK_DEPENDS
    ${CMAKE_CURRENT_LIST_DIR}/sav.js
    ${CMAKE_CURRENT_LIST_DIR}/credits.js
    ${CMAKE_CURRENT_LIST_DIR}/page.js
    ${CMAKE_CURRENT_LIST_DIR}/player-pre.js
    ${CMAKE_CURRENT_LIST_DIR}/player.js)

rp6502_use_version_header(rp6502-emu ${RP6502_SRC}/core/sys/version.c emu_core)

# There is one web output. build/web/bundle is the shippable web player
# sample, and the link writes rp6502.js and rp6502.wasm straight into it so
# that the engine exists exactly once.
set_target_properties(rp6502-emu PROPERTIES
    OUTPUT_NAME rp6502
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bundle")
add_custom_target(web_bundle ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_LIST_DIR}/dist" "${CMAKE_BINARY_DIR}/bundle"
    COMMAND ${CMAKE_COMMAND} -E copy
        "${RP6502_ROOT}/tests/roms/adventure.rp6502"
        "${CMAKE_BINARY_DIR}/bundle"
    COMMENT "Assembling web bundle (build/web/bundle) + adventure.rp6502"
    VERBATIM)
add_dependencies(web_bundle rp6502-emu)

# The web player's own tests, which Node runs (ctest in build/web).
enable_testing()
add_subdirectory(${RP6502_ROOT}/tests/host/web tests/host/web)
