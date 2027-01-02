include(${RP6502_ROOT}/submodules.cmake)
rp6502_submodule(vendor/chips SENTINEL chips/w65c02.h
    WANTS "the emulated 6502 and 6522")

include(CheckIPOSupported)
check_ipo_supported(RESULT ipo_ok OUTPUT ipo_msg)
set(RP6502_EMU_IPO FALSE)
if(ipo_ok AND CMAKE_BUILD_TYPE STREQUAL "Release")
    set(RP6502_EMU_IPO TRUE)
endif()

include(${RP6502_SRC}/core/gen.cmake)
# SAVE:, a FatFs volume in the running program's .sav, whose template is
# generated with the rest.
include(${RP6502_SRC}/osal/fat/fat.cmake)
rp6502_gen_c()

add_library(emu_core STATIC
    ${RP6502_SRC}/core/hid/hid_null.c
    ${RP6502_SRC}/core/sys/event.c
    ${RP6502_SRC}/core/sys/event_window.c
    ${RP6502_SRC}/core/sys/event_pointer.c
    ${RP6502_SRC}/core/sys/event_pads.c
    ${RP6502_SRC}/core/sys/proc.c
    ${RP6502_SRC}/core/tim/clk.c
    ${RP6502_SRC}/core/tim/os.c
    ${RP6502_SRC}/core/tim/tim.c
    ${RP6502_SRC}/core/tim/tz.c
    ${RP6502_SRC}/core/aud/mix.c
    ${RP6502_SRC}/core/aud/pcm.c
    ${RP6502_SRC}/core/aud/rsmp.c
    ${RP6502_SRC}/core/dap/dbg.c
    ${RP6502_SRC}/core/dap/dwarf_cursor.c
    ${RP6502_SRC}/core/dap/dwarf_elf.c
    ${RP6502_SRC}/core/dap/dwarf_frame.c
    ${RP6502_SRC}/core/dap/dwarf_info.c
    ${RP6502_SRC}/core/dap/dwarf_line.c
    ${RP6502_SRC}/core/dap/overlay.c
    ${RP6502_SRC}/core/dap/prof.c
    ${RP6502_SRC}/core/dap/program.c
    ${RP6502_SRC}/core/hid/hid.c
    ${RP6502_SRC}/core/hid/keyboard.c
    ${RP6502_SRC}/core/hid/key.c
    ${RP6502_SRC}/core/hid/mouse.c
    ${RP6502_SRC}/core/hid/gamepad.c
    ${RP6502_SRC}/core/hid/tablet.c
    ${RP6502_SRC}/core/hid/vtkey.c
    ${RP6502_SRC}/core/hid/vtmouse.c
    ${RP6502_SRC}/core/hid/hostkey.c
    ${RP6502_SRC}/core/hid/paste_host.c
    ${RP6502_SRC}/core/hid/typed.c
    ${RP6502_SRC}/core/rom/nodrive.c
    ${RP6502_SRC}/core/rom/rom.c
    ${RP6502_SRC}/core/rom/deposit.c
    ${RP6502_SRC}/core/rom/asset.c
    ${RP6502_SRC}/core/rom/pump.c
    ${RP6502_SRC}/core/sys/buf1k.c
    ${RP6502_SRC}/core/sys/random.c
    ${RP6502_SRC}/core/sys/div64.c
    ${RP6502_SRC}/core/sys/ring.c
    ${RP6502_SRC}/core/sys/timer.c
    ${RP6502_SRC}/core/sys/config.c
    ${RP6502_SRC}/core/com/com.c
    ${RP6502_SRC}/core/com/manifold.c
    ${RP6502_SRC}/core/com/manifold_tx.c
    ${RP6502_SRC}/core/com/tio.c
    ${RP6502_SRC}/core/com/rln.c
    ${RP6502_SRC}/core/wdc/bus.c
    ${RP6502_SRC}/core/wdc/phi2.c
    ${RP6502_SRC}/core/wdc/resb.c
    ${RP6502_SRC}/core/wdc/sram.c
    ${RP6502_SRC}/core/sys/xram.c
    ${RP6502_SRC}/core/ria/regs.c
    ${RP6502_SRC}/core/sys/pix.c
    ${RP6502_SRC}/core/api/xreg0.c
    ${RP6502_SRC}/core/api/xreg1.c
    ${RP6502_SRC}/core/ria/ria.c
    ${RP6502_SRC}/core/vga/vga.c
    ${RP6502_SRC}/core/wdc/via.c
    ${RP6502_SRC}/core/wdc/cpu.c
    ${RP6502_SRC}/core/sys/sys.c
    ${RP6502_SRC}/core/sys/sst.c
    ${RP6502_SRC}/core/api/api.c
    ${RP6502_SRC}/core/api/proc.c
    ${RP6502_SRC}/core/api/arg.c
    ${RP6502_SRC}/core/api/attr.c
    ${RP6502_SRC}/core/api/dir.c
    ${RP6502_SRC}/core/api/ops.c
    ${RP6502_SRC}/core/str/path.c
    ${RP6502_SRC}/core/str/oem.c
    ${RP6502_SRC}/core/str/unicode.c
    ${RP6502_GEN}/unicode_oem.c
    ${RP6502_SRC}/core/api/std.c
    ${RP6502_SRC}/core/com/console.c
    ${RP6502_SRC}/core/com/tty.c
    ${RP6502_SRC}/core/aud/bel.c
    ${RP6502_SRC}/core/aud/opl.c
    ${RP6502_SRC}/core/aud/psg.c
    ${RP6502_SRC}/core/str/str.c
    ${RP6502_SRC}/core/vga/prog.c
    ${RP6502_SRC}/core/vga/canvas.c
    ${RP6502_SRC}/core/vga/mode/mode.c
    ${RP6502_SRC}/core/vga/mode/mode0.c
    ${RP6502_SRC}/core/vga/mode/mode1.c
    ${RP6502_SRC}/core/vga/mode/mode2.c
    ${RP6502_SRC}/core/vga/mode/mode3.c
    ${RP6502_SRC}/core/vga/mode/mode4.c
    ${RP6502_SRC}/core/vga/mode/mode5.c
    ${RP6502_SRC}/core/vga/mode/mode6.c
    ${RP6502_SRC}/core/term/color.c
    ${RP6502_SRC}/core/term/font.c
    ${RP6502_SRC}/core/term/term.c
    ${RP6502_SRC}/core/term/grid.c
    ${RP6502_SRC}/core/term/screen.c
    ${RP6502_SRC}/core/term/cell.c
    ${RP6502_SRC}/core/term/cell_mode0.c
    ${RP6502_SRC}/core/term/vterm.c
    ${RP6502_SRC}/core/term/vterm_mouse.c
    ${RP6502_SRC}/core/term/draw.c
)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    # sram (core/wdc/sram.c) is a 64 KB tentative definition; -fno-common keeps it in
    # .bss (the modern GCC/Clang default) so macOS ld doesn't warn about reducing its
    # oversized __common alignment.
    target_compile_options(emu_core PRIVATE -fno-common)
    target_compile_options(emu_core PUBLIC
        $<$<COMPILE_LANGUAGE:C>:-Werror=implicit-function-declaration>)
endif()

add_dependencies(emu_core rp6502_gen_c)
include(${RP6502_SRC}/core/dcon.cmake)
rp6502_console_debug_library(emu_core)
rp6502_osal_fat_save(emu_core)
target_include_directories(emu_core PUBLIC
    ${RP6502_GEN}
    ${RP6502_SRC}
    ${RP6502_VENDOR}
)
target_compile_definitions(emu_core PUBLIC
    _GNU_SOURCE
    RP6502_LOCALE=EN
    PICO_PROGRAM_NAME="RP6502-EMU")
include(${RP6502_SRC}/core/log.cmake)
rp6502_log_definitions(emu_core PUBLIC)
if(NOT MSVC)
    target_link_libraries(emu_core PUBLIC m)
endif()

# Link-time optimization is for what ships: emu_core here, and each host
# gives RP6502_EMU_IPO to its own shipped target and the libraries only it
# links. Nothing else in a tree, tests and the vendor libraries they link
# among them, is compiled for it.
set_property(TARGET emu_core PROPERTY INTERPROCEDURAL_OPTIMIZATION ${RP6502_EMU_IPO})

# rp6502_test_library(<lib>) makes <lib>_test: a library as the tests link it,
# without link-time optimization. An object built for LTO makes the link LTO
# whatever the executable asks for (GCC's lto-wrapper, MSVC's /GL to /LTCG,
# Clang's bitcode), and a test buys nothing with it: a test link takes 8
# seconds of processor with LTO and a tenth of one without. Where <lib> has
# no LTO, <lib>_test is <lib>. Otherwise it is the same sources with the same
# settings, compiled again.
function(rp6502_test_library lib)
    set(_test ${lib}_test)
    get_target_property(_ipo ${lib} INTERPROCEDURAL_OPTIMIZATION)
    if(NOT _ipo)
        add_library(${_test} ALIAS ${lib})
        return()
    endif()
    add_library(${_test} STATIC $<TARGET_PROPERTY:${lib},SOURCES>)
    foreach(_what INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
        set_property(TARGET ${_test} PROPERTY ${_what}
            $<TARGET_PROPERTY:${lib},${_what}>)
        set_property(TARGET ${_test} PROPERTY INTERFACE_${_what}
            $<TARGET_PROPERTY:${lib},INTERFACE_${_what}>)
    endforeach()
    set_property(TARGET ${_test} PROPERTY LINK_LIBRARIES
        $<TARGET_PROPERTY:${lib},LINK_LIBRARIES>)
    # Read here, because $<TARGET_PROPERTY> leaves a $<LINK_ONLY> in it as text.
    get_target_property(_links ${lib} INTERFACE_LINK_LIBRARIES)
    if(_links)
        set_property(TARGET ${_test} PROPERTY INTERFACE_LINK_LIBRARIES ${_links})
    endif()
    # The sources of emu_core include generated headers.
    add_dependencies(${_test} rp6502_gen_c)
endfunction()

# Each host's root finishes emu_core before it adds its tests, which call this.
function(rp6502_emu_core_test)
    if(NOT TARGET emu_core_test)
        rp6502_test_library(emu_core)
    endif()
endfunction()
