/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The FPGA hosts' process glue, host/fpga/sw/proc.c, through the Pocket's
 * seam in its fpga_host.h, with the core's process rules,
 * core/api/proc.c, on a machine with no exec, and the null drive,
 * core/rom/nodrive.c, that names the staged ROM, with stand-ins for the
 * card, the machine and the console. A chain's end is counted by the console's
 * clear of its type-ahead, which proc_chain_end makes once.
 */

#include "host/fpga/sw/proc.h"
#include "host/pocket/sw/fs.h"
#include "core/api/api.h"
#include "core/api/arg.h"
#include "core/com/com.h"
#include "core/com/manifold.h"
#include "core/rom/nodrive.h"
#include "core/str/oem.h"
#include "core/sys/sst.h"
#include "core/sys/sys.h"

#include "utest.h"

#include <stdlib.h>
#include <string.h>

static int pproc_chain_ends;

void com_rx_clear(void) { pproc_chain_ends++; }
void com_end_reset(void) {}
void manifold_flush(void) {}
void oem_restore_code_page(void) {}

void sys_stop(void) {}
void sys_end(void) {}
bool std_exec_refused(void) { return false; }
void sys_break_request(void) {}
bool sys_active(void) { return false; }

/* What the sources linked here name and the test never reaches. */
bool sys_running(void) { return false; }
uint16_t api_platform_errno(api_errno num) { return (uint16_t)num; }

char *os_dir_path_hold(const char *path) { return strdup(path); }
void os_dir_path_drop(char *path) { free(path); }

/* The code page is ASCII here, so a UTF-8 name is its own. */
size_t oem_from_utf8(const char *u8, char *dst, size_t dstsz)
{
    size_t len = strlen(u8);
    if (len < dstsz)
        memcpy(dst, u8, len + 1);
    return len;
}

int fs_rom_open_host(const char *host, api_errno *err)
{
    (void)host;
    *err = API_ENOENT;
    return -1;
}

/* What Get File says the ROM slot holds, or NULL for nothing bound, which
 * sw/fs.c records on the null drive. */
static const char *pproc_bound;

const char *fs_rom_record(void)
{
    return pproc_bound ? nodrive_set(pproc_bound, pproc_bound) : NULL;
}

/* The staged ROM starts: restaged, then running. */
static void pproc_start(const char *bound)
{
    pproc_bound = bound;
    proc_restage();
    proc_run();
}

/* A start by name from the Pocket's menu: the launcher goes before the stop,
 * the stop fans out, and the menu's ROM is staged. */
static void pproc_menu_load(const char *bound)
{
    proc_cancel_launcher();
    proc_stop();
    pproc_start(bound);
}

UTEST(pproc, a_restage_names_the_staged_rom_on_the_null_drive)
{
    pproc_start("/Assets/rp6502/common/hello.rp6502");
    ASSERT_STREQ(":hello.rp6502", arg_index(0));
    ASSERT_STREQ(":hello.rp6502", proc_running());
    ASSERT_STREQ("/Assets/rp6502/common/hello.rp6502", nodrive_file(":hello.rp6502"));
    ASSERT_EQ(NULL, arg_index(1));
}

UTEST(pproc, a_restage_with_no_name_leaves_argv_empty)
{
    pproc_start("/Assets/rp6502/common/hello.rp6502");
    pproc_start(NULL);
    ASSERT_EQ(NULL, arg_index(0));
    ASSERT_STREQ("", proc_running());
}

/* With no exec a launcher can never be other than the running program, so
 * its stop ends the chain rather than starting it again. */
UTEST(pproc, a_launcher_that_stops_ends_its_chain)
{
    pproc_start("/Assets/rp6502/common/launcher.rp6502");
    proc_set_launcher(true);
    ASSERT_TRUE(proc_is_launcher());
    pproc_chain_ends = 0;
    proc_stop();
    ASSERT_EQ(1, pproc_chain_ends);
    ASSERT_FALSE(proc_has_launcher());
    ASSERT_STREQ("", proc_running());
}

UTEST(pproc, a_menu_load_ends_the_chain_once)
{
    pproc_start("/Assets/rp6502/common/launcher.rp6502");
    proc_set_launcher(true);
    pproc_chain_ends = 0;
    pproc_menu_load("/Assets/rp6502/common/next.rp6502");
    ASSERT_EQ(1, pproc_chain_ends);
    ASSERT_FALSE(proc_has_launcher());
    ASSERT_STREQ(":next.rp6502", arg_index(0));
}

UTEST_MAIN();
