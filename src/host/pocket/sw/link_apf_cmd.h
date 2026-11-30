/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug link's APF file monitor, the part with no hardware in it: the
 * command lines link_apf.c takes on channel 2, the test pattern, and the
 * quoting of names in its answers. The host tests build it alone. The
 * protocol is in src/host/pocket/link/README.md.
 *
 *   [#TAG] ping
 *   [#TAG] open SLOT PATH FLAGS SIZE [POLLSLOT]
 *   [#TAG] write SLOT OFFSET LEN SEED
 *   [#TAG] read SLOT OFFSET LEN [SEED]
 *   [#TAG] dt SLOT
 *   [#TAG] table
 *   [#TAG] getfile SLOT
 *   [#TAG] flush SLOT
 *   [#TAG] sleep MS
 *   [#TAG] busy
 *
 * A number is decimal or 0x hex. PATH is a word, or a double-quoted
 * string in which \" \\ and \xHH are escapes, so any byte can be sent. */

#ifndef _HOST_POCKET_SW_LINK_APF_CMD_H_
#define _HOST_POCKET_SW_LINK_APF_CMD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The longest line taken, the longest path, and the longest tag. */
#define LINK_APF_LINE_MAX 1100u
#define LINK_APF_PATH_MAX 256u
#define LINK_APF_TAG_MAX 16u

/* The File slots of data.json an open, read or write may name: only the
 * debug slot, sw/bridge.h's SLOT_DEBUG, which nothing else touches. The
 * ROM, the firmware and the .sav's slot are left alone. */
#define LINK_APF_SLOT_LO 2u
#define LINK_APF_SLOT_HI 2u
/* A write goes through the 512-byte parameter window and a read into the
 * slot's 32 KB window in the staging store. */
#define LINK_APF_WRITE_MAX 512u
#define LINK_APF_READ_MAX 0x8000u
#define LINK_APF_SLEEP_MAX 600000u

typedef enum
{
    LINK_APF_PING,
    LINK_APF_OPEN,
    LINK_APF_WRITE,
    LINK_APF_READ,
    LINK_APF_DT,
    LINK_APF_TABLE,
    LINK_APF_GETFILE,
    LINK_APF_FLUSH,
    LINK_APF_SLEEP,
    LINK_APF_BUSY,
} link_apf_op_t;

typedef struct
{
    link_apf_op_t op;
    char tag[LINK_APF_TAG_MAX]; /* "#..." as given, or empty */
    uint32_t slot;
    uint32_t slot2; /* open's POLLSLOT */
    uint32_t off;
    uint32_t len;
    uint32_t seed;
    bool has_seed;
    uint32_t flags;
    uint32_t size;
    uint32_t ms;
    uint32_t path_len;
    uint8_t path[LINK_APF_PATH_MAX]; /* NUL-terminated, path_len bytes */
} link_apf_cmd_t;

/* The op's name, as typed. */
const char *link_apf_op_name(link_apf_op_t op);

/* Parses one line, without its end. False with *why, a short reason, for
 * a line that is not a command; c->tag is filled either way when the line
 * has one. */
bool link_apf_parse(const char *line, link_apf_cmd_t *c, const char **why);

/* The test pattern's byte at file position pos, for a seed. apfmon.py has
 * the same function. */
uint8_t link_apf_pattern(uint32_t seed, uint32_t pos);

/* Writes n bytes of name to out as a double-quoted string, printable ASCII
 * as itself and \" \\ \xHH otherwise, NUL-terminated, cut short to fit
 * cap. Returns the length written. */
size_t link_apf_quote(char *out, size_t cap, const uint8_t *name, size_t n);

/* Writes n bytes as lowercase hex to out, which holds 2n+1. */
void link_apf_hex(char *out, const uint8_t *b, size_t n);

#endif /* _HOST_POCKET_SW_LINK_APF_CMD_H_ */
