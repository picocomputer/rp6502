cmake_minimum_required(VERSION 3.21)

project(rp6502-emu C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(${CMAKE_CURRENT_LIST_DIR}/../../core/build.cmake)

include(${RP6502_ROOT}/version.cmake)

if(WIN32)
    set(RP6502_OSAL ${RP6502_SRC}/osal/windows)
    set(RP6502_SOKOL_OS ${CMAKE_CURRENT_LIST_DIR}/windows)
elseif(APPLE)
    set(RP6502_OSAL ${RP6502_SRC}/osal/macos)
    set(RP6502_SOKOL_OS ${CMAKE_CURRENT_LIST_DIR}/macos)
else()
    set(RP6502_OSAL ${RP6502_SRC}/osal/linux)
    set(RP6502_SOKOL_OS ${CMAKE_CURRENT_LIST_DIR}/linux)
endif()

# The FPGA hosts' firmware C has its tests in this tree (tests/host/pocket
# and mister), so their generated headers join the generators before
# emu.cmake makes the generated targets.
include(${RP6502_SRC}/host/pocket/machine.cmake)
include(${RP6502_SRC}/host/mister/machine.cmake)
include(${RP6502_SRC}/core/emu.cmake)
if(WIN32)
    include(${RP6502_SRC}/osal/windows/windows.cmake)
    rp6502_osal_windows(emu_core TRANSPORT overlapped)
    target_sources(emu_core PRIVATE ${RP6502_SRC}/osal/windows/console.c
        ${RP6502_SRC}/osal/windows/thread.c)
else()
    include(${RP6502_SRC}/osal/posix/posix.cmake)
    rp6502_osal_posix(emu_core TRANSPORT aio)
    target_sources(emu_core PRIVATE ${RP6502_OSAL}/os.c
        ${RP6502_SRC}/osal/posix/console.c
        ${RP6502_SRC}/osal/posix/thread.c)
endif()

target_include_directories(emu_core PUBLIC ${CMAKE_CURRENT_LIST_DIR})
# The desktop's clipboard is its own (app/clip.c).
target_sources(emu_core PRIVATE ${RP6502_SRC}/core/hid/clip_utf8.c)

include(${RP6502_SRC}/host/sokol/sokol.cmake)

if(NOT WIN32 AND NOT APPLE)
    # Linux draws with GLES3 through EGL, which every GPU driver has, the
    # Raspberry Pi's too, where desktop GL stops short of what sokol asks for.
    find_package(X11)
    find_path(EGL_INCLUDE_DIR EGL/egl.h)
    find_library(EGL_LIBRARY EGL)
    find_path(GLES3_INCLUDE_DIR GLES3/gl3.h)
    find_library(GLES3_LIBRARY GLESv2)
    find_path(PULSE_INCLUDE_DIR pulse/pulseaudio.h)
    find_library(PULSE_LIBRARY pulse)
    # Only PipeWire's headers: linux/pipewire.c loads libpipewire at run time,
    # so the emulator still starts where there is none.
    find_path(PIPEWIRE_INCLUDE_DIR pipewire/pipewire.h PATH_SUFFIXES pipewire-0.3)
    find_path(SPA_INCLUDE_DIR spa/support/plugin.h PATH_SUFFIXES spa-0.2)
    if(NOT EGL_INCLUDE_DIR OR NOT EGL_LIBRARY OR NOT GLES3_INCLUDE_DIR OR NOT GLES3_LIBRARY OR
       NOT X11_FOUND OR NOT X11_Xi_FOUND OR NOT X11_Xcursor_FOUND OR
       NOT PULSE_INCLUDE_DIR OR NOT PULSE_LIBRARY OR
       NOT PIPEWIRE_INCLUDE_DIR OR NOT SPA_INCLUDE_DIR)
        message(FATAL_ERROR
            "rp6502-emu needs the desktop dev stack. On Debian/Ubuntu:\n"
            "  sudo apt-get install libegl-dev libgles-dev libx11-dev libxi-dev libxcursor-dev libpulse-dev libpipewire-0.3-dev")
    endif()
    find_package(Threads REQUIRED)
    # emu_core holds osal/posix/thread.c.
    target_link_libraries(emu_core PUBLIC Threads::Threads)
endif()

add_executable(rp6502-emu
    ${RP6502_EMU_APP}
    ${RP6502_SRC}/host/sokol/cli/main.c
    ${RP6502_SRC}/host/sokol/cli/streams.c
    ${RP6502_SRC}/host/sokol/cli/console.c
    ${RP6502_SRC}/host/sokol/cli/log.c
    ${RP6502_EMU_WINDOW}
    ${RP6502_SRC}/host/sokol/app/prompt.c
    ${RP6502_SOKOL_OS}/entry.c
    ${RP6502_SOKOL_OS}/gamepad.c
    ${RP6502_SOKOL_OS}/audio.c
    ${RP6502_SRC}/host/sokol/app/gamepad.c)
target_link_libraries(rp6502-emu PRIVATE emu_core)
set_property(TARGET rp6502-emu PROPERTY INTERPROCEDURAL_OPTIMIZATION ${RP6502_EMU_IPO})
target_compile_definitions(rp6502-emu PRIVATE SOKOL_NO_ENTRY RP6502_PAD_HOST)

if(WIN32)
    target_compile_definitions(rp6502-emu PRIVATE SOKOL_D3D11 _BSD_SOURCE)
    # The XInput runtime is not linked here because windows/gamepad.c loads it
    # by name at run time.
    target_link_libraries(rp6502-emu PRIVATE d3d11 dxgi shell32 hid user32 ole32 avrt)
    # A console program, which a shell waits for and gives its console. The
    # manifest keeps Windows from opening one when no shell started it, but
    # Windows before 11 24H2 does not read that and shows a console window
    # behind the emulator's.
    #
    # RP6502_EMU_NO_CONSOLE is for shipping a game with the emulator, where
    # that window would only puzzle the player. It links a GUI program, which
    # never has a console on any Windows. The cost is the command line: a
    # shell does not wait for it, and --help and the rest print nothing there.
    # Output that is redirected to a file or a pipe still arrives.
    option(RP6502_EMU_NO_CONSOLE "Windows: link the emulator with no console" OFF)
    if(RP6502_EMU_NO_CONSOLE)
        # mainCRTStartup keeps main() as the entry point rather than the
        # WinMain a GUI program would otherwise want.
        if(MSVC)
            target_link_options(rp6502-emu PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
        else()
            target_link_options(rp6502-emu PRIVATE -mwindows)
        endif()
    elseif(MSVC)
        target_sources(rp6502-emu PRIVATE ${RP6502_SOKOL_OS}/rp6502-emu.manifest)
    endif()
    # Windows is the only platform without getopt
    rp6502_submodule(vendor/wingetopt SENTINEL src/getopt.c
        WANTS "getopt on Windows")
    add_subdirectory(${RP6502_VENDOR}/wingetopt wingetopt)
    target_link_libraries(rp6502-emu PRIVATE wingetopt)
elseif(APPLE)
    target_compile_definitions(rp6502-emu PRIVATE SOKOL_METAL)
    # macos/gamepad.c imports GameController, and sokol's macOS backends are
    # Objective-C, so these are compiled as Objective-C rather than C.
    set_source_files_properties(
        ${RP6502_SRC}/host/sokol/app/sokol.c
        ${RP6502_SRC}/host/sokol/app/app.c
        ${RP6502_SRC}/host/sokol/app/prompt.c
        ${RP6502_SRC}/host/sokol/app/gfx.c
        ${RP6502_SRC}/host/sokol/app/input.c
        ${RP6502_SOKOL_OS}/entry.c
        ${RP6502_SOKOL_OS}/gamepad.c
        PROPERTIES COMPILE_FLAGS "-x objective-c")
    target_link_libraries(rp6502-emu PRIVATE
        "-framework Cocoa" "-framework QuartzCore" "-framework Metal"
        "-framework MetalKit" "-framework AudioToolbox" "-framework CoreAudio"
        "-framework GameController")
else()
    target_compile_definitions(rp6502-emu PRIVATE SOKOL_GLES3)
    target_sources(rp6502-emu PRIVATE ${RP6502_SOKOL_OS}/pipewire.c)
    target_link_libraries(rp6502-emu PRIVATE
        ${EGL_LIBRARY} ${GLES3_LIBRARY} X11::X11 X11::Xi X11::Xcursor
        ${PULSE_LIBRARY}
        ${CMAKE_DL_LIBS} Threads::Threads)
    target_include_directories(rp6502-emu PRIVATE
        ${EGL_INCLUDE_DIR} ${GLES3_INCLUDE_DIR} ${PULSE_INCLUDE_DIR}
        ${PIPEWIRE_INCLUDE_DIR} ${SPA_INCLUDE_DIR})
endif()

rp6502_use_version_header(rp6502-emu ${RP6502_SRC}/core/sys/version.c emu_core)

if(WIN32)
    # RC is not one of project()'s languages, and CMake enables a language for
    # a directory rather than for a target, so it is enabled here. Both rc.exe
    # and windres accept the file.
    enable_language(RC)
    configure_file(${RP6502_SOKOL_OS}/version.rc.in version.rc @ONLY)
    target_sources(rp6502-emu PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/version.rc)
endif()

if(APPLE)
    # MACOSX_BUNDLE_INFO_PLIST substitutes only CMake's own MACOSX_BUNDLE_*
    # variables and the version fields here are ours, so the plist is
    # configured before it is handed over.
    configure_file(${RP6502_SOKOL_OS}/Info.plist.in Info.plist @ONLY)
    set_target_properties(rp6502-emu PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_BINARY_DIR}/Info.plist)
endif()

rp6502_emu_debugger(rp6502-emu)

enable_testing()
set(RP6502_TEST_TREE sokol)
include(${RP6502_ROOT}/tests/rp6502_tests.cmake)
add_subdirectory(${RP6502_ROOT}/tests/host/emu tests/host/emu)
add_subdirectory(${RP6502_ROOT}/tests/host/pico tests/host/pico)
add_subdirectory(${RP6502_ROOT}/tests/host/fat tests/host/fat)
add_subdirectory(${RP6502_ROOT}/tests/host/xcheck tests/host/xcheck)
add_subdirectory(${RP6502_ROOT}/tests/host/pocket tests/host/pocket)
add_subdirectory(${RP6502_ROOT}/tests/host/mister tests/host/mister)
add_subdirectory(${RP6502_ROOT}/tests/host/vttest tests/host/vttest)
add_subdirectory(${RP6502_ROOT}/tests/cpu tests/cpu)
add_subdirectory(${RP6502_ROOT}/tests/filetest tests/filetest)
add_subdirectory(${RP6502_ROOT}/tests/rp6asm tests/rp6asm)
