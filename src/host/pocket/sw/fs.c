/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * See fs.h. The host's file commands, as measured on the owner's Pocket
 * (src/host/pocket/README.md has them all): a path must be absolute; Open
 * File's size table follows every open and resize; a Slot Write past the
 * end of the file lands at its end; a Slot Read wholly past it fails.
 */

#include "bridge.h"
#include "fs.h"
#include "host/fpga/sw/stage.h"

#include "core/rom/nodrive.h"
#include "core/sys/sst.h"
#include "host/host.h"
#include "osal/fat/save.h"
#include "osal/fs.h"

#include <string.h>

#define FS_PARAM_FLAGS 256
#define FS_PARAM_SIZE 260

/* pocket_file runs one command at a time and reports its status in one
 * register. Each command is issued under a worker id, this unit's or the
 * debug link monitor's, and fs_owner records the id of the command in
 * flight. A wait for the bridge can collect the status of the monitor's
 * command, so fs_reap stores each status under the id in fs_owner, where
 * its own worker finds it. */
#define FS_W_NONE 0u
#define FS_W_SYS 1u
#define FS_W_EXT 2u
#define FS_W_MAX 3u

static uint8_t fs_owner;
static bool fs_mail[FS_W_MAX];
static uint32_t fs_mail_st[FS_W_MAX];
/* When each status was collected, on the uptime clock. */
static uint32_t fs_mail_at[FS_W_MAX];

/* The .sav of the ROM fs_rom_record found, empty with none. */
static char fs_sav[FS_NAME_MAX];

/* A savestate is made with no command in flight, and the ROM and its .sav
 * are recorded again before a load's rows run (sw/sleep.c). */
#define FS_POCKET_SST(X)                                                    \
    X(SKIP, fs_owner, "a bridge command in flight, which a save waits out") \
    X(SKIP, fs_mail)                                                        \
    X(SKIP, fs_mail_st)                                                     \
    X(SKIP, fs_mail_at)                                                     \
    X(SKIP, fs_sav, "recorded again from the ROM slot")
SST_TABLE(fs_pocket, FS_POCKET_SST)

static void fs_start(uint32_t who, uint32_t op)
{
    fs_owner = (uint8_t)who;
    fs_mail[who] = false;
    FILE_CTL = op;
}

static void fs_reap(void)
{
    if (fs_owner == FS_W_NONE)
        return;
    uint32_t v = FILE_CTL;
    if (v & (FILE_ST_BUSY | FILE_ST_DRAIN))
        return;
    fs_mail[fs_owner] = true;
    fs_mail_st[fs_owner] = v;
    fs_mail_at[fs_owner] = UPTIME_LO;
    fs_owner = FS_W_NONE;
}

static bool fs_poll(uint32_t who, uint32_t *st)
{
    fs_reap();
    if (!fs_mail[who])
        return false;
    fs_mail[who] = false;
    *st = fs_mail_st[who];
    return true;
}

bool fs_idle(void)
{
    return fs_owner == FS_W_NONE;
}

#if RP6502_CONSOLE_DEBUG
bool fs_ext_start(uint32_t op)
{
    if (fs_owner != FS_W_NONE)
        return false;
    fs_start(FS_W_EXT, op);
    return true;
}

bool fs_ext_poll(uint32_t *st, uint32_t *at)
{
    fs_reap();
    if (!fs_mail[FS_W_EXT])
        return false;
    fs_mail[FS_W_EXT] = false;
    *st = fs_mail_st[FS_W_EXT];
    *at = fs_mail_at[FS_W_EXT];
    return true;
}
#endif

/* pocket_file starts a command only while it is idle. A FILE_CTL write made
 * while a command is in flight is lost, and the status that follows is the
 * earlier command's, so a command first waits for the one in flight, which
 * can only be the monitor's, to finish. The registers are set after that
 * wait, since the monitor's command reads them until it ends. */
static void fs_wait_free(void)
{
    while (fs_owner != FS_W_NONE)
        fs_reap();
}

static uint32_t fs_command(uint32_t op)
{
    uint32_t st;
    fs_start(FS_W_SYS, op);
    while (!fs_poll(FS_W_SYS, &st))
        ;
    return st;
}

static bool fs_failed(uint32_t st)
{
    return (st & (FILE_ST_ERR | FILE_ST_TIMEOUT)) != 0;
}

/* The bytes of src into the write window from off, each word most
 * significant byte first, as the host reads the bridge. */
static void fs_win_put(uint32_t off, const uint8_t *src, uint32_t len)
{
    for (uint32_t i = 0; i < len; i += 4)
    {
        uint32_t w = 0;
        for (uint32_t j = 0; j < 4; j++)
            if (i + j < len)
                w |= (uint32_t)src[i + j] << (24 - 8 * j);
        FILE_WIN[(off + i) >> 2] = w;
    }
}

/* The host reads the path in the parameter struct as a byte stream, most
 * significant byte of each word first, but reads each integer field as a
 * whole bridge word. An integer is therefore written as a word rather than
 * packed like the path, which would turn flags of 3 into 0x03000000. */
static void fs_win_u32(uint32_t off, uint32_t v)
{
    FILE_WIN[off >> 2] = v;
}

#define FS_DT_PAIRS 20

static uint32_t fs_dt(uint32_t word)
{
    FILE_ID = word;
    fs_command(FILE_OP_DT);
    return FILE_RESULT;
}

bool fs_slot_len(uint32_t slot, uint32_t *len)
{
    fs_wait_free();
    for (uint32_t i = 0; i < FS_DT_PAIRS; i++)
        if (fs_dt(i * 2) == slot)
        {
            *len = fs_dt(i * 2 + 1);
            return true;
        }
    return false;
}

/* Hardware measurements show that the host writes the whole 256-byte
 * response struct on every Get File and leaves a NUL at offset 0 when the
 * slot is bound to nothing, so an empty name means an unbound slot. */
bool fs_getfile(uint32_t slot, char *out, size_t cap)
{
    if (cap)
        out[0] = 0;
    fs_wait_free();
    FILE_ID = slot;
    FILE_BRIDGE = GETFILE_BRIDGE;
    if (fs_failed(fs_command(FILE_OP_GETFILE)))
        return false;
    char name[FS_NAME_MAX];
    stage_copy(name, GETFILE_WIN, FS_NAME_MAX - 1);
    name[FS_NAME_MAX - 1] = 0;
    size_t len = strlen(name);
    if (!len || len >= cap)
        return false;
    memcpy(out, name, len + 1);
    return true;
}

uint32_t fs_open(uint32_t slot, const char *card, uint32_t flags, uint32_t size)
{
    size_t len = strlen(card);
    if (len >= FS_NAME_MAX)
        return FS_RC_MALFORMED;
    uint8_t pad[FS_NAME_MAX] = {0};
    memcpy(pad, card, len);
    fs_wait_free();
    FILE_ID = slot;
    fs_win_put(0, pad, FS_NAME_MAX);
    fs_win_u32(FS_PARAM_FLAGS, flags);
    fs_win_u32(FS_PARAM_SIZE, size);
    uint32_t st = fs_command(FILE_OP_OPEN);
    return (st & FILE_ST_TIMEOUT) ? FS_RC_FAIL : (st & FILE_ST_ERR) >> 1;
}

bool fs_slot_read(uint32_t slot, uint32_t off, uint32_t len)
{
    fs_wait_free();
    FILE_ID = slot;
    FILE_OFFSET = off;
    FILE_BRIDGE = SLOT_WIN_BRIDGE(slot);
    FILE_LENGTH = len;
    return !fs_failed(fs_command(FILE_OP_READ));
}

bool fs_slot_write(uint32_t slot, uint32_t off, const void *src, uint32_t len)
{
    fs_wait_free();
    fs_win_put(0, (const uint8_t *)src, len);
    FILE_ID = slot;
    FILE_OFFSET = off;
    FILE_BRIDGE = FILE_WIN_BASE;
    FILE_LENGTH = len;
    return !fs_failed(fs_command(FILE_OP_WRITE));
}

int fs_rom_adopt(api_errno *err)
{
    uint32_t len;
    if (!fs_slot_len(FS_SLOT_ROM, &len))
    {
        *err = API_EIO;
        return -1;
    }
    return stage_rom_adopt(len, err);
}

const char *fs_rom_record(void)
{
    char card[FS_NAME_MAX];
    fs_sav[0] = 0;
    if (!fs_getfile(FS_SLOT_ROM, card, sizeof card))
        return NULL;
    const char *rom = nodrive_set(card, card);
    if (rom && !save_file_in(fs_sav, sizeof fs_sav, FS_SAVES_PATH, card))
        fs_sav[0] = 0;
    return rom;
}

/* Every ROM's .sav is in the one folder the host keeps for the core's
 * saves, not beside the ROM, as a game player's are in its frontend's
 * save folder. */
const char *host_save_file(void)
{
    return fs_sav[0] ? fs_sav : NULL;
}

/* A program names no card path, so only the ROM's ":name" has one. */
bool fs_host_path(const char *path, char *buf, size_t size)
{
    const char *host = path[0] == ':' ? nodrive_file(path) : NULL;
    size_t len = host ? strlen(host) : size;
    if (len >= size)
        return false;
    memcpy(buf, host, len + 1);
    return true;
}

/* Only the loader opens a ROM, for reading, by the ":name" of the one in
 * the ROM slot. No drive holds one. */
int fs_rom_open(const char *path, uint8_t flags, api_errno *err)
{
    if (flags != FS_RD)
    {
        *err = API_EINVAL;
        return -1;
    }
    if (path[0] == ':')
        return nodrive_open(path, err);
    *err = API_ENOENT;
    return -1;
}

/* The ROM slot holds the file fs_rom_record named, the only one there is,
 * and after a wake the host has loaded it again, so its image is taken as
 * it is. */
int fs_rom_open_host(const char *host, api_errno *err)
{
    (void)host;
    return fs_rom_adopt(err);
}

/* The ROM's descriptor is the only one here; FatFs hands out the files. */
std_rw_result fs_std_close(int desc, api_errno *err)
{
    if (stage_rom_desc(desc))
        return stage_rom_close();
    *err = API_EBADF;
    return STD_ERROR;
}

std_rw_result fs_std_read(int desc, char *buf, uint32_t count, uint32_t *got,
                          api_errno *err)
{
    *got = 0;
    if (stage_rom_desc(desc))
        return stage_rom_read(buf, count, got);
    *err = API_EBADF;
    return STD_ERROR;
}

int fs_std_lseek(int desc, int8_t whence, int32_t off, int32_t *pos,
                 api_errno *err)
{
    if (stage_rom_desc(desc))
        return stage_rom_lseek(whence, off, pos, err);
    *err = API_EBADF;
    return -1;
}
