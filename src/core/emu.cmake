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
    RP6502_EXFAT=0
    # FatFs's one volume, SAVE:, and a lock for each of its eight files, its
    # eight directories and the one fat_names_dir opens (osal/fat/fs.c).
    RP6502_FF_VOLUMES=1
    RP6502_FF_LOCK=17
    # No format command, so no f_mkfs and none of the Pico monitor's format
    # hooks that it calls; SAVE: is formatted from its template.
    RP6502_FF_MKFS=0
    RP6502_LOCALE=EN
    PICO_PROGRAM_NAME="RP6502-EMU")
include(${RP6502_SRC}/core/log.cmake)
rp6502_log_definitions(emu_core PUBLIC)
if(NOT MSVC)
    target_link_libraries(emu_core PUBLIC m)
endif()

set_property(TARGET emu_core PROPERTY INTERPROCEDURAL_OPTIMIZATION ${RP6502_EMU_IPO})
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ${RP6502_EMU_IPO})
# GCC's objects carry machine code beside the LTO bytecode, so the tests,
# which link without LTO (rp6502_add_test), link them as they are. The
# emulators link with LTO and use the bytecode.
if(RP6502_EMU_IPO AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(emu_core PRIVATE -ffat-lto-objects)
endif()
