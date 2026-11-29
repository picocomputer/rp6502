/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _CORE_ROM_ROM_H_
#define _CORE_ROM_ROM_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/api/std.h"

typedef struct
{
    uint32_t addr, len, crc;
} rom_record_t;

/* The packer caps every memory chunk at 1024 bytes and never lets one cross a
 * 64 KB page (tools/rp6502.py), so no record in a .rp6502 is larger than this.
 * The pump refuses anything bigger. */
#define ROM_RECORD_MAX 1024

/* One .rp6502 being read, one record per rom_pump_next. The pump reads both
 * the header lines and the record data into buf1k (core/sys/buf1k.h), where
 * a record's data stays until the next read. */
typedef struct
{
    int fd;
    uint32_t pos;      /* file offset of the next unread line */
    uint32_t prog_end; /* the program records end here; 0 means run to EOF */
    uint32_t assets_start;
    bool vec_lo, vec_hi; /* a CRC-checked record covered $FFFC, and one covered $FFFD */
} rom_pump_t;

typedef enum
{
    ROM_PUMP_RECORD,
    ROM_PUMP_SKIP,  /* a comment or blank line */
    ROM_PUMP_EOF,   /* no more program records */
    ROM_PUMP_ERROR, /* *err is the driver's, or ENOEXEC for a bad or short image */
} rom_pump_result;

bool rom_pump_open(rom_pump_t *p, const char *path, api_errno *err);
bool rom_pump_open_fd(rom_pump_t *p, int fd, api_errno *err);

/* Whether the first n bytes of a file head a ROM that rom_pump_open would
 * open: a shebang naming rp6502, and a "#>" line after it, if there is one,
 * that parses. ROM_HEAD bytes, or the whole of a shorter file, are enough. */
#define ROM_HEAD (2 * ROM_RECORD_MAX)
bool rom_head_ok(const char *head, size_t n);
rom_pump_result rom_pump_next(rom_pump_t *p, rom_record_t *rec, api_errno *err);
bool rom_pump_complete(const rom_pump_t *p); /* both reset-vector bytes arrived */
void rom_pump_close(rom_pump_t *p);

/* An installed ":name" and its host file (alias.c).
 *
 * host is a host path (osal/fs.h), and the install stores its absolute form.
 * name is in the code page, without the ":", and rom_alias_insert takes it
 * from the last part of host. An install replaces an earlier one of the same
 * name. Each insert returns the installed name, a string held in the alias
 * table, or NULL when it fails.
 *
 * rom_alias_resolve returns the absolute host path installed under path,
 * without copying it, or NULL when path is not an installed ":name".
 * rom_alias_open opens a ROM image for reading by any name rom_load accepts:
 * the host path of an install, or else path itself through fs_rom_open. */
const char *rom_alias_insert(const char *host);
const char *rom_alias_insert_as(const char *host, const char *name);
bool rom_alias_remove(const char *name);
const char *rom_alias_resolve(const char *path);
int rom_alias_open(const char *path, api_errno *err);

/* Load a .rp6502 into ram[]/xram[]. The path may be a drive path or an
 * installed ":name", which rom_load resolves. The named assets are not read:
 * only the start of the asset directory is kept, so a ROM: open scans the file
 * for the entry on demand. Returns false on any format or CRC error. */
bool rom_load(const char *path);

/* rom_load on a descriptor already open on an image, which the host staged
 * for an FPGA machine. The load owns fd from here, as rom_load owns what it
 * opens. */
bool rom_load_fd(int fd);

/* The console message for the reason that the last rom_load or rom_load_fd
 * failed. */
const char *rom_load_error(void);

/* Each machine that links rom.c defines this: one record of a load, landed
 * where the bus would have left it. */
void rom_deposit(const rom_record_t *rec, const uint8_t *buf);

/* The loader hands its descriptor and asset-directory offset to the ROM: drive,
 * which owns the descriptor from here; rom_assets_reset closes it. */
void rom_asset_adopt(int fd, uint32_t assets_start);
bool rom_asset_find(const char *name, uint32_t *base, uint32_t *len);
int rom_asset_fd(void);
uint32_t rom_asset_dir(void);

bool rom_std_handles(const char *path);
int rom_std_open(const char *path, uint8_t flags, api_errno *err);
std_rw_result rom_std_close(int desc, api_errno *err);
std_rw_result rom_std_read(int desc, char *buf, uint32_t count, uint32_t *bytes_read, api_errno *err);
std_rw_result rom_std_sync(int desc, api_errno *err);
int rom_std_lseek(int desc, int8_t whence, int32_t offset, int32_t *pos, api_errno *err);
bool rom_std_ident(int desc, sst_cursor_t *c);
int rom_std_reopen(sst_cursor_t *c, uint8_t mode, api_errno *err);
void rom_assets_reset(void);

/* Read a named asset into buf, NUL-terminated and truncated to bufsz-1. Returns
 * the number of bytes read, or -1 if no ROM is loaded, the asset is absent, buf
 * is unusable, or the seek or read fails. */
long rom_read_asset(const char *name, char *buf, size_t bufsz);

/* Bumped on each successful rom_load, so the debugger's ROM Help viewer can
 * tell that the ROM changed while its window was open. */
uint32_t rom_generation(void);

extern const sst_table_t asset_sst;

/* A stop closes the image, as the Pico's monitor does, because the stop also
 * clears the running program's name that a savestate reopens it by. A failed
 * savestate load closes it too: rom_fd is only ever what a load or the loader
 * opened, so the close is safe, and STD's reset, later in the list and so run
 * first, has already closed the ROM: windows that read through it. */
#define ASSET_DRIVER DRIVER(          \
    STOP(rom_assets_reset)            \
    RESET(rom_assets_reset)           \
    SST("ASET", asset)                \
    STD(.handles = rom_std_handles,   \
        .open = rom_std_open,         \
        .close = rom_std_close,       \
        .read = rom_std_read,         \
        .sync = rom_std_sync,         \
        .lseek = rom_std_lseek,       \
        .refuses_exec = true)         \
    STD_SST(.ident = rom_std_ident,   \
            .reopen = rom_std_reopen, \
            .resumes_writes = false))

#endif /* _CORE_ROM_ROM_H_ */
