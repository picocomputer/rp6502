/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Debugger overlay layout persistence. The config file is owned by ImGui's
 * settings system: this module is only the file-path resolution (--ini override,
 * else <os-config-dir>/dbgui.ini) plus read-file -> LoadIniSettingsFromMemory and
 * SaveIniSettingsToMemory -> write-file. Window geometry rides in ImGui's built-in
 * [Window] handler; the window open-flags ([Chips]) and the [RP6502][PICO]
 * device block ride in custom ImGuiSettingsHandlers registered in dbgui.cc. No
 * chips-UI dependency here.
 */

#include "imgui.h"

extern "C"
{
#include "host/sokol/dbg/dbgui.h"        /* dbgui_set_config_file (the public C entry point) */
#include "host/sokol/dbg/dbgui_layout.h" /* load/save */
#include "osal/os.h"                /* os_config_dir, os_ensure_parent_dir, os_fopen */
}

#include <cstdio>
#include <cstdlib>
#include <cstring>

static char *g_cfg_override; /* --ini <file>, or null for the OS default file */

void dbgui_set_config_file(const char *path)
{
    std::free(g_cfg_override);
    g_cfg_override = (path && *path) ? strdup(path) : nullptr;
}

/* The config file path (override, else <os-config-dir>/dbgui.ini); its parent
 * directory is created. Null if there is nowhere to write it. Caller frees. */
static char *dbgui_config_path(void)
{
    char *path;
    if (g_cfg_override)
        path = strdup(g_cfg_override);
    else
    {
        char *dir = os_config_dir();
        if (!dir)
            return nullptr;
        static const char tail[] = "/dbgui.ini";
        path = (char *)std::malloc(std::strlen(dir) + sizeof tail);
        if (path)
            std::sprintf(path, "%s%s", dir, tail);
        std::free(dir);
    }
    if (path)
        os_ensure_parent_dir(path);
    return path;
}

void dbgui_layout_load(void)
{
    char *path = dbgui_config_path();
    if (!path)
        return;
    FILE *f = os_fopen(path, "rb");
    std::free(path);
    if (!f)
        return; /* no file yet: windows keep their compile-time defaults */
    /* The whole of it, however long the layout has made it. */
    size_t n = 0, cap = 16384;
    char *buf = (char *)std::malloc(cap);
    for (size_t got; buf && (got = std::fread(buf + n, 1, cap - n, f)) > 0;)
        if ((n += got) == cap)
            buf = (char *)std::realloc(buf, cap *= 2);
    std::fclose(f);
    if (buf)
        ImGui::LoadIniSettingsFromMemory(buf, n);
    std::free(buf);
}

void dbgui_layout_save(void)
{
    char *path = dbgui_config_path();
    if (!path)
        return;
    size_t n = 0;
    const char *ini = ImGui::SaveIniSettingsToMemory(&n);
    FILE *f = os_fopen(path, "wb");
    std::free(path);
    if (!f)
        return;
    std::fwrite(ini, 1, n, f);
    std::fclose(f);
}
