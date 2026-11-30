/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_ROM_NODRIVE_H_
#define _CORE_ROM_NODRIVE_H_

#include "core/api/api.h"
#include "core/sys/sst.h"
#include <stdbool.h>

/* The null drive of every machine but the Pico: the one ROM the host started
 * with from outside the drives its program sees, a game player's content,
 * the page's ROM, an FPGA host's staged ROM, or a desktop file that no
 * drive path names. A program
 * knows it only by its ":name", in argv[0], and the machine reopens it by
 * that name to load it, to EXEC it again, and to read its assets after a
 * savestate, and puts its .sav beside the host's file.
 *
 * nodrive_set records host, the host's file, as that ROM, in place of the
 * one before. host is in the host's syntax and UTF-8, and absolute, because
 * a program may move the working directory before the file is opened
 * again; a host whose ROM has no path, as the MiSTer's in its slot, gives
 * the file's name. given is the path the file was named by, which host is
 * the absolute form of, or host again. The ":name" is the last part of
 * given in the code page in force, so a symlink's file is named after the
 * symlink, not its target. It returns the ":name", or NULL, with the
 * record as it was, when that name is empty or with its ":" longer than
 * API_PATH_MAX. nodrive_clear forgets it, as a host does when it boots a
 * ROM from a drive, so no savestate of that program names one.
 *
 * nodrive_file returns the host's file when rom is the ":name", compared
 * ignoring case as the firmware compares names, and NULL otherwise.
 * nodrive_open opens it for reading through fs_rom_open_host (osal/fs.h),
 * and any other ":name" is ENODEV, a drive the machine lacks. */
const char *nodrive_set(const char *given, const char *host);
void nodrive_clear(void);
const char *nodrive_file(const char *rom);
int nodrive_open(const char *rom, api_errno *err);

/* A savestate names the ROM, and a load on a machine that holds another, or
 * none, refuses, since the program's argv[0] and its assets would name a
 * file this machine does not have. A savestate made with none names none,
 * and loads whatever this machine holds. */
extern const sst_table_t nodrive_sst;

#define NODRIVE_DRIVER DRIVER( \
    SST("NODR", nodrive))

#endif /* _CORE_ROM_NODRIVE_H_ */
