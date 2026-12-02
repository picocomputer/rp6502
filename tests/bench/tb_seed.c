/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/sys/random.h"
#include "host/host.h"
#include "tb_seed.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t host_seed(void)
{
    return 0x6502C0DE;
}

/* A copy, so a test that stops early never leaves the host naming a
 * buffer that is gone. */
static char tb_save_path[4096];

void tb_set_save_file(const char *path)
{
    snprintf(tb_save_path, sizeof tb_save_path, "%s", path ? path : "");
}

const char *host_save_file(void)
{
    return tb_save_path[0] ? tb_save_path : NULL;
}

/* The test bench's host is a Mac when a test says so (tb_seed.h). */
bool tb_mac_keys;

bool host_mac_keys(void)
{
    return tb_mac_keys;
}

/* The test bench's host has a clipboard, empty until something is put in
 * it, as a desktop's is. When a test says so (tb_seed.h) it has none, as
 * the RIA has none, and the machine then keeps its own; or it has one that
 * cannot be asked for, as a web page's cannot, which a test reads with
 * tb_clipboard_text. */
static char *tb_clipboard;

const char *tb_clipboard_text(void)
{
    return tb_clipboard ? tb_clipboard : "";
}

const char *host_clipboard_get(void)
{
    return tb_clipboard_text();
}

void host_clipboard_set(const char *utf8)
{
    const size_t n = strlen(utf8) + 1;
    free(tb_clipboard);
    tb_clipboard = malloc(n);
    memcpy(tb_clipboard, utf8, n);
}
