/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_DRIVERS_H_
#define _HOST_DRIVERS_H_

/* The machine.h of the machine being built, which may be the web's or
 * libretro's in place of the one beside this file: in angle brackets, so
 * the include path is searched and not this file's folder first. */
#include <machine.h>
#include "core/sys/driver.h"
#include "core/api/api.h"
#include "core/api/xreg.h"
#include "core/sys/random.h"
#include "core/tim/clk.h"
#include "core/api/dir.h"
#include "osal/fs.h"
#include "osal/fat/save.h"
#include "core/api/proc.h"
#include "core/sys/proc.h"
#include "core/api/std.h"
#include "core/com/console.h"
#include "core/com/tty.h"
#include "core/tim/os.h"
#include "core/aud/mix.h"
#include "core/aud/opl.h"
#include "core/aud/psg.h"
#include "core/com/com.h"
#include "core/com/manifold.h"
#include "core/hid/typed.h"
#include "core/com/tio.h"
#include "core/hid/gamepad.h"
#include "core/hid/clip.h"
#include "core/hid/keyboard.h"
#include "core/hid/mouse.h"
#include "core/hid/tablet.h"
#include "core/term/vterm_mouse.h"
#include "core/wdc/sram.h"
#include "core/sys/xram.h"
#include "core/ria/ria.h"
#include "core/ria/regs.h"
#include "core/api/arg.h"
#include "core/aud/bel.h"
#include "core/vga/canvas.h"
#include "core/vga/mode/mode0.h"
#include "core/vga/mode/mode6.h"
#include "core/vga/prog.h"
#include "core/rom/rom.h"
#include "core/rom/nodrive.h"
#include "core/aud/pcm.h"
#include "core/str/oem.h"
#include "core/com/rln.h"
#include "core/str/str.h"
#include "core/term/font.h"
#include "core/term/draw.h"
#include "core/vga/vga_emu.h"
#include "core/wdc/bus.h"
#include "core/wdc/cpu.h"
#include "core/wdc/via.h"
#include "core/wdc/phi2.h"

/* core/sys/sys.c reads this list forward for init, run and the two task
 * columns, and backward for stop and break.
 *
 * VGA comes before BUS because vga_task advances the beam one scanline and
 * bus_task then runs the 6502 up to it. DRAW comes before VGA because
 * vga_init programs the console canvas, which sets the terminal's height.
 * DRAW comes before VTERM_MOUSE because a savestate walks the list in
 * order, and the mouse's load checks its points against the screens' rows
 * DRAW's load lays out. CLIP comes before TYPED because the keyboard
 * queue's load checks the paste being typed against the buffers CLIP's
 * load fills. NODRIVE comes after PROC and before FAT_SAVE and ASSET, so a
 * state of another ROM on no drive is refused for that before its .sav or
 * its image is looked for. FAT_SAVE comes after PROC, because its load
 * mounts the .sav of the program CHAN's load has named, and before STD and
 * DIR, whose loads reopen what is open on it and whose STOPs close what
 * they have before it unmounts. OEM_FS comes before FAT_SAVE, so FatFs has
 * the saved code page before the names of what is open on SAVE: are taken
 * in it. OEM comes after FONT, because oem_init gives the terminal its
 * page, which font_init would put back to 437. */
#define RP6502_MACH_DRIVERS                                    \
    RIA_DRIVER, REGS_DRIVER, SRAM_DRIVER, XRAM_DRIVER,         \
    ARG_DRIVER, PROC_CHAIN_DRIVER, PROC_DRIVER, NODRIVE_DRIVER,\
    OEM_FS_DRIVER, FAT_SAVE_DRIVER, STR_DRIVER,                \
    ASSET_DRIVER, MANIFOLD_DRIVER, MANIFOLD_TX_DRIVER,         \
    COM_DRIVER, STD_DRIVER, CONSOLE_DRIVER, TTY_DRIVER,        \
    TIO_DRIVER, RLN_DRIVER, API_DRIVER, XREG_DRIVER,           \
    DRAW_DRIVER, MODE0_DRIVER, KEYBOARD_DRIVER, MOUSE_DRIVER,  \
    GAMEPAD_DRIVER, TABLET_DRIVER, VTERM_MOUSE_DRIVER,         \
    FONT_DRIVER, OEM_DRIVER,                                   \
    VGA_DRIVER, CANVAS_DRIVER, PROG_DRIVER, MODE6_DRIVER,      \
    CLIP_DRIVER, TYPED_DRIVER,                                 \
    PSG_DRIVER, OPL_DRIVER, AUD_DRIVER, BEL_DRIVER,            \
    TIM_DRIVER, DIR_DRIVER, CLK_DRIVER, RANDOM_DRIVER,         \
    PHI2_DRIVER, CPU_DRIVER, VIA_DRIVER, BUS_DRIVER

/* open() tries these drivers' STD rows in order for a path with a drive
 * name, and the last row is the boot drive. On the desktop that is the
 * host's own drive, FS: or the Windows letters. A page or a game player
 * gives its program no drive of the host's (RP6502_HOST_DRIVE 0), so there
 * SAVE: is the only drive and the boot drive, and the launch of a ROM with
 * no .sav checks that the page or the frontend could keep one
 * (std_only_portable). */
#if RP6502_HOST_DRIVE
#define RP6502_STD_DRIVERS                           \
    CONSOLE_DRIVER, TTY_DRIVER,                      \
    ASSET_DRIVER, PCM_DRIVER,                        \
    FAT_SAVE_DRIVER, FS_DRIVER
#else
#define RP6502_STD_DRIVERS                           \
    CONSOLE_DRIVER, TTY_DRIVER,                      \
    ASSET_DRIVER, PCM_DRIVER,                        \
    FAT_SAVE_DRIVER
#endif

/* No host attaches a serial port to this machine, so the only bytes that ever
 * reach the UART source are the terminal's replies to a program's queries,
 * which core/com/manifold.c promotes into that ring. */
#define RP6502_COM_SOURCES                       \
    [COM_SOURCE_KEYBOARD] = TYPED_COM_SOURCE,  \
    [COM_SOURCE_UART] = MANIFOLD_UART_SOURCE

#endif /* _HOST_DRIVERS_H_ */
