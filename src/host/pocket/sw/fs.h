/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_POCKET_SW_FS_H_
#define _HOST_POCKET_SW_FS_H_

/* The card, through APF's file commands, which pocket_file.sv sends to the
 * host one at a time. The Pocket's program has one drive, SAVE:, a FatFs
 * volume in its ROM's .sav (osal/fat/save.h), whose backing, sw/sav.c, is
 * the .sav on the card through the File slot SLOT_SAV. The ROM is the
 * null drive's one ROM (core/rom/nodrive.h), the image the host staged in
 * the ROM slot, opened through host/fpga/sw/stage.h, and its descriptor is
 * the only one this unit's STD calls take. A card path here is absolute,
 * in UTF-8, as Get File gives it and Open File takes it. */

#include "core/api/api.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The folder the Pocket's OS keeps for this core's saves, where every
 * ROM's .sav is, by the ROM's file name. The package ships it, since the
 * host makes no folders. */
#define FS_SAVES_PATH "/Saves/rp6502/common"

/* The ROM is the first slot in data.json because a hot reload writes the
 * new image through the first slot record. */
#define FS_SLOT_ROM 0

/* The longest card path, with its NUL, that Open File and Get File carry. */
#define FS_NAME_MAX 256

/* Open File's flags: with both, the host makes a file that is not there,
 * size bytes long; with FS_DS_RESIZE alone it sets the size of one that
 * is. Neither only opens. */
#define FS_DS_CREATE 1u
#define FS_DS_RESIZE 2u

/* Open File's results: opened, and opened by a create, which is also the
 * result of a create into a folder that is not there, where the host
 * makes nothing; not found; and a path that is not absolute. FS_RC_FAIL
 * is any other, a deadline that passed included. */
#define FS_RC_OPENED 0u
#define FS_RC_CREATED 1u
#define FS_RC_NOT_FOUND 3u
#define FS_RC_MALFORMED 4u
#define FS_RC_FAIL 7u

/* Opens the image in the ROM slot, host/fpga/sw/stage.h's STAGE_DESC_ROM,
 * which is clear of the FatFs descriptors. data.json makes the slot
 * required, so the host always has a file in it, and a size of 0 is an
 * empty file, opened as one for the loader to refuse. */
int fs_rom_adopt(api_errno *err);

/* The file in the ROM slot, by Get File, recorded as the null drive's one
 * ROM, with its .sav in FS_SAVES_PATH, which host_save_file then gives.
 * Returns its ":name", or NULL when the slot holds nothing. */
const char *fs_rom_record(void);

/* No pocket_file command is in flight. Every command of this unit is
 * waited out before it returns, so only the debug link's monitor leaves
 * one in flight across passes of the main loop, and a savestate is made
 * only between them. */
bool fs_idle(void);

#if RP6502_CONSOLE_DEBUG
/* One command for the debug link's monitor, sw/link_apf.c, which sets the
 * command's registers itself while fs_idle. fs_ext_start starts op and is
 * false while another command is in flight. fs_ext_poll is true once the
 * command is done, with its final FILE_CTL status in *st and in *at the
 * uptime when the status was collected, which may be inside another
 * caller's wait for the bridge. */
bool fs_ext_start(uint32_t op);
bool fs_ext_poll(uint32_t *st, uint32_t *at);
#endif

/* The size table's length of slot, false when the table has no entry for
 * it. The host sets it at every Open File; a Slot Write leaves it. */
bool fs_slot_len(uint32_t slot, uint32_t *len);

/* Get File: the card path bound to slot into out, false when it holds
 * nothing or the path does not fit cap. */
bool fs_getfile(uint32_t slot, char *out, size_t cap);

/* Open File of card on slot, which binds the slot to it: an FS_RC_. */
uint32_t fs_open(uint32_t slot, const char *card, uint32_t flags, uint32_t size);

/* Slot Read of len bytes at off of slot's file into its window,
 * SLOT_WIN(slot), at most FILE_XFER_MAX. */
bool fs_slot_read(uint32_t slot, uint32_t off, uint32_t len);

/* Slot Write of len bytes of src at off of slot's file, at most
 * FILE_WIN_SIZE. One that starts past the end of the file is put at its
 * end by the host, so off is never past it. */
bool fs_slot_write(uint32_t slot, uint32_t off, const void *src, uint32_t len);

#endif /* _HOST_POCKET_SW_FS_H_ */
