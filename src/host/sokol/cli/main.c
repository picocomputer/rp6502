/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "core/sys/config.h"
#include "core/com/manifold.h"
#include "core/str/oem.h"
#include "core/sys/sys.h"
#include "core/str/str.h"
#include "core/sys/proc.h"
#include "core/api/proc.h"
#include "host/sokol/app/entry.h"
#include "host/sokol/app/gfx.h"
#include "host/sokol/app/app.h"
#include "host/sokol/app/run.h"
#include "host/sokol/app/evq_machine.h"
#ifdef __EMSCRIPTEN__
#include "host/web/link.h"
#endif
#include "osal/os.h"
#include "osal/console.h"
#include "core/aud/mix.h"
#include "core/dap/dbg.h"
#include "host/sokol/cli/png.h"
#include "core/sys/random.h"
#include "host/host.h"
#include "core/rom/rom.h"
#include "osal/fs.h"
#include "core/wdc/sram.h"
#include "core/sys/xram.h"
#include "core/wdc/phi2.h"
#include "core/vga/vga_emu.h"
#include "host/sokol/cli/cli.h"
#include "host/sokol/cli/script.h"
#include "host/sokol/cli/console.h"
#include "host/sokol/cli/streams.h"
#include "host/sokol/cli/credits.h"
#include "core/sys/version.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef EMU_WITH_DEBUGGER
#include "core/dap/dap.h"
#include "host/sokol/dbg/dbgui.h"
#endif

static uint32_t g_fb[VGA_MAX_WIDTH * VGA_MAX_HEIGHT];

/* What the window shows the machine by. */
static void apply_window_options(const cli_options *o)
{
    if (o->have_bg)
        gfx_set_bgcolor((uint8_t)o->bg_r, (uint8_t)o->bg_g, (uint8_t)o->bg_b);
    gfx_set_filter(o->scale_filter);
    gfx_set_fixed_aspect(o->fixed_aspect);
}

static void apply_options(const cli_options *o)
{
    apply_window_options(o);
    if (o->mute)
        aud_set_enabled(false);
    app_set_unpaced(o->unpaced);
    /* Run flat out, the machine keeps no pace, its console's line least of
     * all. */
    manifold_set_paced(!o->unpaced);
}

#ifdef EMU_WITH_DEBUGGER
/* DAP mode (--dap): the program arrives in the client's launch request rather
 * than on the command line, so the machine is still held here and dap.cpp
 * boots the ROM with proc_exec_request. The window opens anyway, with the
 * debugger overlay, so the program is visible while the client drives it. */
static int run_dap(const cli_options *o)
{
    dbg_set_active(true);

    apply_options(o);

    if (o->rom_args)
        dap_set_default_args(o->n_rom_args, o->rom_args);
    /* The machine's lock first, which the adapter's handlers take. */
    run_setup();
    dap_start(); /* the window's machine pumps it each step (run.c) */
    /* The window never closes itself on halt, because the client ends the
     * session and the final screen has to stay up until it disconnects. */
    return entry_run(g_fb, o->scale, o->have_scale, false);
}
#endif


/* host_seed returns the first seed of the program's RNG, chosen once from the
 * OS. A script's seed command restarts the RNG from a seed of its own. */
static uint32_t run_seed;
static bool run_seed_taken;

uint32_t host_seed(void)
{
    if (!run_seed_taken)
    {
        run_seed = os_random();
        run_seed_taken = true;
    }
    return run_seed;
}

static const char *save_file;

const char *host_save_file(void)
{
    return save_file;
}

/* A --save-file that is not absolute is taken from the drive and folder the
 * emulator starts in, and made absolute here because a program's CHDIR moves
 * the process. On Windows only a drive with a separator, or two
 * leading separators, is absolute: "\x" is on the current drive and "C:x" is
 * in the current folder of C:. */
static const char *save_file_from(const char *file)
{
    char base[3] = ".";
    const char *rest = file;
#ifdef _WIN32
    bool drive = file[0] && file[1] == ':';
    rest += drive ? 2 : 0;
    bool rooted = rest[0] == '/' || rest[0] == '\\';
    if (rooted && (drive || rest[1] == '/' || rest[1] == '\\'))
        return file;
    if (drive || rooted)
        memcpy(base, file, drive ? 2 : 1);
    rest += rooted;
#else
    if (file[0] == '/')
        return file;
#endif
    char *abs = fs_host_realpath(base);
    char *joined = abs ? malloc(strlen(abs) + strlen(rest) + 2) : NULL;
    if (joined)
        sprintf(joined, "%s/%s", abs, rest);
    free(abs);
    return joined;
}

int main(int argc, char **argv)
{
    os_console_attach();
#ifdef _WIN32
    argv = entry_argv_utf8(&argc);
    if (!argv)
    {
        fprintf(stderr, "rp6502-emu: cannot read the command line\n");
        return 1;
    }
#endif
    app_set_break(os_console_break_asked, os_console_break_exit);
    cli_options o;
    cli_options_init(&o);
    if (cli_parse_args(argc, argv, &o))
    {
        cli_usage(stderr, argv[0]);
        script_usage(stderr);
        return 2;
    }
    if (o.help)
    {
        cli_usage(stdout, argv[0]);
        script_usage(stdout);
        return 0;
    }

    if (o.list_options)
    {
        cli_list_options(stdout);
        return 0;
    }
    if (o.version)
    {
        printf("%s\n", version_string());
        return 0;
    }
    if (o.credits)
    {
        printf("%s%s\n%s", EMU_CREDITS_TITLE, version_string(), EMU_CREDITS);
        return 0;
    }

#ifdef __EMSCRIPTEN__
    /* The web player's page is its window, and the machine is the worker's,
     * which runs the rest of this (host/web/link.h). */
    if (!link_machine())
    {
        apply_window_options(&o);
        /* The frame the page first shapes its box by, before the machine's
         * first: the console the machine will start on. */
        if (o.fixed_aspect)
            vga_set_console_size(o.console_w, o.console_h);
        return entry_run(g_fb, o.scale, o.have_scale, !o.debug);
    }
#endif

#ifdef EMU_WITH_DEBUGGER
    if (o.ini)
        dbgui_set_config_file(o.ini);
#else
    if (o.ini)
    {
        fprintf(stderr, "rp6502-emu: built without debugger support\n");
        return 1;
    }
#endif

    if (o.have_frames && !o.screenshot && !o.crc)
    {
        fprintf(stderr, "rp6502-emu: --frames only applies to --screenshot or --crc; "
                        "a script's frames are its own (see 'run')\n");
        return 2;
    }

    /* The command-line settings are applied as config before sys_init.
     * Everything after sys_init needs the drivers and the resolved code page,
     * because converting argv is per code page. */
    if (o.phi2_khz > 0)
    {
        if (o.phi2_khz > UINT16_MAX || !phi2_set_khz((uint16_t)o.phi2_khz))
        {
            fprintf(stderr, "rp6502-emu: --phi2 %d out of range (%d-%d)\n",
                    o.phi2_khz, PHI2_MIN_KHZ, PHI2_MAX_KHZ);
            return 1;
        }
    }
    if (o.code_page > 0)
    {
        if (o.code_page > UINT16_MAX || !oem_set_code_page((uint16_t)o.code_page))
        {
            fprintf(stderr, "rp6502-emu: unsupported code page %d\n", o.code_page);
            return 1;
        }
    }
    /* The console is sized before sys_init, where vga_init brings the machine
     * up on the console canvas, so the terminal is laid out for that size from
     * the first frame. */
    if (o.fixed_aspect)
        vga_set_console_size(o.console_w, o.console_h);
    /* Set before sys_init, which is where sram_init and xram_init fill. */
    uint32_t memseed = o.have_memseed ? o.memseed : os_random();
    sram_set_fill(!o.have_memfill, o.memfill, memseed);
    xram_set_fill(!o.have_memfill, o.memfill, memseed);
    script_set_memory(o.have_memfill, o.memfill, memseed);
    sys_init();

    streams_mirror_stderr();

    save_file = o.save_file ? save_file_from(o.save_file) : NULL;
    if (o.save_file && !save_file)
    {
        fprintf(stderr, "rp6502-emu: cannot take the save file '%s'\n", o.save_file);
        return 1;
    }

    /* Install ROMs before the boot load, or an exec, can resolve them. An
     * install keeps its host path in UTF-8, as given, and an argument passed
     * to the program is converted to OEM. The first install's name is copied
     * at once, because a later install of the same name replaces it. */
    char first_install[API_PATH_MAX + 1] = "";
    for (int i = 0; i < o.n_installs; i++)
    {
        const char *name = rom_alias_insert(o.installs[i]);
        if (!name)
        {
            fprintf(stderr, "rp6502-emu: cannot install '%s'\n", o.installs[i]);
            return 1;
        }
        if (i == 0)
            snprintf(first_install, sizeof first_install, ":%s", name);
    }

    static char args_store[2048];
    static char *args_oem[64];
    if (o.rom_args)
    {
        size_t used = 0;
        if (o.n_rom_args > (int)(sizeof args_oem / sizeof *args_oem))
        {
            fprintf(stderr, "rp6502-emu: ROM argv overflow\n");
            return 1;
        }
        for (int i = 0; i < o.n_rom_args; i++)
        {
            size_t room = sizeof args_store - used;
            if (oem_from_utf8(o.rom_args[i], args_store + used, room) >= room)
            {
                fprintf(stderr, "rp6502-emu: ROM argv overflow\n");
                return 1;
            }
            args_oem[i] = args_store + used;
            used += strlen(args_oem[i]) + 1;
        }
        o.rom_args = args_oem;
    }

    if (o.dap && o.script)
    {
        fprintf(stderr, "rp6502-emu: --dap and --script cannot both drive the machine\n");
        return 2;
    }
    if (o.headless && (o.script || o.screenshot || o.crc || o.dap || o.debug))
    {
        fprintf(stderr, "rp6502-emu: --headless cannot be combined with --script, "
                        "--screenshot, --crc, --dap or --debug\n");
        return 2;
    }
    if (o.console && (o.script || o.crc || o.dap))
    {
        fprintf(stderr, "rp6502-emu: --stdin cannot be combined with --script, "
                        "--crc or --dap\n");
        return 2;
    }

#ifdef EMU_WITH_DEBUGGER
    if (o.dap)
        return run_dap(&o);
#else
    if (o.dap)
    {
        fprintf(stderr, "rp6502-emu: built without debugger/DAP support\n");
        return 1;
    }
#endif

    char *rom = NULL; /* owned; NULL means none was named */
    if (o.rom)
        rom = machine_rom_path(o.rom);
    else if (o.n_installs > 0)
        rom = strdup(first_install);
    if ((o.rom || o.n_installs > 0) && !rom)
    {
        fprintf(stderr, "rp6502-emu: cannot load ROM '%s'\n",
                o.rom ? o.rom : o.installs[0]);
        return 1;
    }

    if (!rom)
    {
        /* With no ROM, --screenshot and --crc have no canvas to capture and
         * --script and --headless have no program to run, so only a host that
         * can still be given one -- by drag and drop -- goes on to open a
         * window. */
        if (o.screenshot || o.crc || o.script || o.headless || !entry_wait_for_rom())
        {
            cli_usage(stderr, argv[0]);
            script_usage(stderr);
            return 2;
        }
        apply_options(&o);
        if (o.debug)
            dbg_set_active(true);
        streams_mirror_stdout();
        return entry_run(g_fb, o.scale, o.have_scale, !o.debug);
    }

    if (o.rom_args && !proc_argv_fits(rom, o.n_rom_args, o.rom_args))
    {
        fprintf(stderr, "rp6502-emu: ROM argv overflow\n");
        free(rom);
        return 1;
    }
    /* With no window there is no frame to keep smooth, so a file transfer
     * completes before the call returns and lands on the same scanline every
     * run. */
    if (o.headless || o.script || o.screenshot || o.crc)
        fs_std_immediate(true);
    bool booted = proc_boot(rom, o.n_rom_args, o.rom_args, 0);
    free(rom);
    if (!booted)
    {
        /* proc_boot said why on the machine's console, which no window on this
         * path ever shows, so the reason is repeated here. */
        fprintf(stderr, "rp6502-emu: %s", proc_boot_error());
        return 1;
    }

    /* A script, a screenshot and a CRC draw into this frame. A window points
     * vga at its frames itself (run.h), and a headless run draws none. */
    if (o.script || o.screenshot || o.crc)
        vga_set_framebuffer(g_fb);

    apply_options(&o);

    /* An active debugger puts bus.c on its per-cycle loop, which costs at
     * 8 MHz, so it is turned on only where one was asked for. */
    if (o.dap || o.debug)
        dbg_set_active(true);

    /* Armed before the machine starts so the script's first check sees the
     * program's first output. The script's names come from the .sym file
     * beside the booted ROM, which for an install is the last file given
     * that name. */
    if (o.script &&
        !script_load(o.script, o.rom ? o.rom : rom_alias_resolve(first_install)))
        return 1;

    /* A host terminal becomes the machine's console and carries its screen,
     * so it is already showing everything the mirror below would repeat. */
    bool console_is_terminal = o.console && console_open(!o.headless);

    /* The program's stdout on the host's too, except where host stdout is
     * already the emulator's own channel: a script's replies, a CRC. */
    if (!o.script && !o.crc && !console_is_terminal)
        streams_mirror_stdout();

    sys_commit();

    if (o.headless)
    {
        /* Paced the way a window paces, without one: a deadline a frame ahead
         * and a sleep up to it. A stall of more than three frames, such as a
         * blocking console read, moves the deadline to now rather than being
         * made up in a burst of frames. --phi2 0 drops the sleep. */
        uint64_t deadline = os_mono_ns() + VGA_FRAME_NS;
        while (!proc_exited() && !os_console_break_asked())
        {
            vga_run_frame();
            console_idle();
            if (o.unpaced)
                continue;
            const uint64_t now = os_mono_ns();
            if (deadline > now)
                os_sleep_ns(deadline - now);
            else if (now - deadline > 3 * VGA_FRAME_NS)
                deadline = now;
            deadline += VGA_FRAME_NS;
        }
        proc_shutdown();
        fflush(stdout);
        if (os_console_break_asked())
            os_console_break_exit(); /* does not return */
        return proc_get_exit_code();
    }

    /* A script runs the machine here rather than under a window, so a frame
     * elapses only because the script asked for one. Pacing it against the
     * host's clock would make every frame count a lower bound instead of a
     * number. A script that passed still takes the screenshot or the CRC it
     * asked for; anything else ends the run here. */
    if (script_loaded())
    {
        while (script_running())
        {
            script_task();
            if (script_running())
            {
                vga_run_frame();
                script_listen();
            }
        }
        if (script_exit_code() || !(o.screenshot || o.crc))
        {
            proc_shutdown();
            return script_exit_code();
        }
    }

    if (o.screenshot || o.crc)
    {
        const int frames = o.frames < 1 ? 1 : o.frames;
        for (int i = 0; i < frames; i++)
            vga_run_frame();
        if (o.screenshot)
        {
            int cw, ch;
            vga_canvas_size(&cw, &ch);
            if (!png_write(o.screenshot, cw, ch, g_fb))
                return 1;
            fprintf(stderr, "rp6502-emu: wrote %s (%d frames; cpu %s, exit code %d)\n",
                    o.screenshot, frames, sys_running() ? "running" : "halted", proc_get_exit_code());
        }
        if (o.crc)
        {
            uint32_t crc;
            vga_frame_crc(&crc);
            printf("%08X\n", crc);
        }
        proc_shutdown();
        return 0;
    }

#ifdef __EMSCRIPTEN__
    return link_run(g_fb, !o.debug);
#else
    return entry_run(g_fb, o.scale, o.have_scale, !o.debug);
#endif
}
