# Inside a function body CMAKE_CURRENT_LIST_DIR names the file that called the
# function, so the directory this file lives in is captured here for
# rp6502_emu_debugger below.
set(RP6502_SOKOL ${CMAKE_CURRENT_LIST_DIR})

rp6502_submodule(vendor/sokol SENTINEL sokol_app.h
    WANTS "the emulator's window and input")

# The script language, which a test links too.
set(RP6502_EMU_SCRIPT)
foreach(_part capture class complete devices expr help hold memory names place png script state status value wav)
    list(APPEND RP6502_EMU_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/cli/${_part}.c)
endforeach()

set(RP6502_EMU_APP
    ${CMAKE_CURRENT_LIST_DIR}/cli/cli.c
    ${CMAKE_CURRENT_LIST_DIR}/app/input.c
    ${RP6502_EMU_SCRIPT}
    ${RP6502_SRC}/core/sys/crc32.c
    ${RP6502_SRC}/core/sys/version.c)

set(RP6502_EMU_WINDOW
    ${CMAKE_CURRENT_LIST_DIR}/app/sokol.c
    ${CMAKE_CURRENT_LIST_DIR}/app/icon.c
    ${CMAKE_CURRENT_LIST_DIR}/app/app.c
    ${CMAKE_CURRENT_LIST_DIR}/app/run.c
    ${CMAKE_CURRENT_LIST_DIR}/app/evq.c
    ${CMAKE_CURRENT_LIST_DIR}/app/evq_machine.c
    ${CMAKE_CURRENT_LIST_DIR}/app/clip.c
    ${CMAKE_CURRENT_LIST_DIR}/app/gfx.c)

set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/app/sokol.c
    PROPERTIES COMPILE_DEFINITIONS SOKOL_IMPL)

function(rp6502_emu_debugger tgt)
    rp6502_submodule(vendor/imgui SENTINEL imgui.cpp
        WANTS "the debugger's interface")
    rp6502_submodule(vendor/cppdap SENTINEL CMakeLists.txt
        WANTS "the debug adapter")
    # cppdap keeps its JSON library as a submodule of its own and fails to
    # configure without it, so that submodule is asked for by name here.
    rp6502_submodule(third_party/json SUPER ${RP6502_VENDOR}/cppdap
        SENTINEL include/nlohmann/json.hpp
        WANTS "cppdap's JSON backend")

    set(CPPDAP_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(CPPDAP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(CPPDAP_BUILD_FUZZER OFF CACHE BOOL "" FORCE)
    add_subdirectory(${RP6502_VENDOR}/cppdap cppdap)

    # cppdap goes only into the shipped emulator, so it is built as that is.
    set_property(TARGET cppdap PROPERTY INTERPROCEDURAL_OPTIMIZATION
        ${RP6502_EMU_IPO})

    # -Warray-bounds mis-reads cppdap's dap::any scalar storage
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(cppdap PRIVATE -Wno-array-bounds)
    endif()

    target_sources(${tgt} PRIVATE
        ${RP6502_SRC}/core/dap/dap.cpp
        ${RP6502_SOKOL}/dbg/dbgui_layout.cc
        ${RP6502_SOKOL}/dbg/dbgui.cc
        ${RP6502_SOKOL}/dbg/look.cc
        ${RP6502_SOKOL}/dbg/code.cc
        ${RP6502_SOKOL}/dbg/vars.cc
        ${RP6502_SOKOL}/dbg/mem.cc
        ${RP6502_SOKOL}/dbg/chipwin.cc
        ${RP6502_SOKOL}/dbg/audio.cc
        ${RP6502_SOKOL}/dbg/prof.cc
        ${RP6502_SOKOL}/dbg/heat.cc
        ${RP6502_SOKOL}/dbg/sched.cc
        ${RP6502_SOKOL}/dbg/imgui_impl.cc
        ${RP6502_VENDOR}/imgui/imgui_draw.cpp
        ${RP6502_VENDOR}/imgui/imgui_tables.cpp
        ${RP6502_VENDOR}/imgui/imgui_widgets.cpp
        ${RP6502_VENDOR}/imgui/imgui.cpp)
    target_include_directories(${tgt} PRIVATE ${RP6502_VENDOR}/imgui)
    target_compile_definitions(${tgt} PRIVATE EMU_WITH_DEBUGGER UI_DBG_USE_W65C02 UI_DASM_USE_W65C02)
    target_link_libraries(${tgt} PRIVATE cppdap)
    set_source_files_properties(${RP6502_SOKOL}/dbg/imgui_impl.cc
        PROPERTIES COMPILE_DEFINITIONS "SOKOL_IMGUI_IMPL")
    set_source_files_properties(${RP6502_SOKOL}/dbg/dbgui.cc
        PROPERTIES COMPILE_DEFINITIONS "CHIPS_UI_IMPL")
endfunction()
