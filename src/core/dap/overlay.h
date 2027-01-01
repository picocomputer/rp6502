/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The overlays of a program: code that is loaded in turn at the same addresses.
 * Two sections of its ELF file say what each one is. rp6asm.py writes them
 * (ElfWriter, through Elf.add_memory and Elf.add_overlays in rp6502.py).
 *
 * Both have the type 0x80006502. Every number is 32 bits, little-endian. A name
 * is an offset in the string table that sh_link of the section names, and 0 is
 * no name. A name is a whole path: dialect5.sound is sound in dialect5.
 *
 * .rp6.memory has a row of 6 words (sh_entsize 24) for each section that has
 * bytes or room, and for an empty one of each overlay with no other section
 * that is in it and in no overlay inside it. The names of an overlay are
 * symbols of a section of its own:
 *
 *    0  section  the index of the section in the ELF file. A section in an
 *                overlay with a block has the path in its name: dialect5.CODE
 *    4  memory   0: its addresses are RAM. 1: XRAM
 *    8  overlay  the name of the innermost overlay that it is in. 0: in none.
 *                A segment that several overlays share has the overlay around
 *                them here
 *   12  region   the name of the region that it is in, or that its overlay is
 *                in, the innermost one. 0: in none. For an overlay in XRAM,
 *                the region of XRAM
 *   16  unit     the offset in .debug_info of the unit that is about this
 *                overlay alone. 0xFFFFFFFF without an overlay
 *   20  cie      the offset in .debug_frame of the CIE that is about this
 *                overlay alone. 0xFFFFFFFF without one
 *
 * The init= of a segment is in the header of its section, whether the source
 * says it or not: res is a section with no bytes (SHT_NOBITS). Of those with
 * bytes, data has the flag 0x20000000 in sh_flags, and rom does not.
 *
 * .rp6.overlays has a record of 13 words (sh_entsize 52) for each overlay and
 * each region, and sh_info is how many. It comes right before .rp6.memory, and
 * a program with no overlay and no region has none. A record that is in
 * another comes after it.
 *
 *    0  kind     0: an overlay. 1: a region
 *    4  name     its path. Word 8 of a row of .rp6.memory that is in it is
 *                the same number
 *    8  overlay  the index of the record of the overlay that it is in.
 *                0xFFFFFFFF: in none. A region in a region has the overlay
 *                of that one
 *   12  region   the index of the record of the region that it is in: of an
 *                overlay, the one where it takes its turn, and of a region,
 *                the one around it. 0xFFFFFFFF: in none, an overlay of the
 *                machine or of a block, a region that is in no region
 *   16  start    its first address. An overlay with no region reaches from
 *                its lowest part to its highest
 *   20  end      the address after its last
 *   24  bits     see below
 *   28  byte     the address of the byte that tells whether it is there
 *                (bit 2), in RAM or in XRAM (bit 9)
 *   32  value    the value of that byte (bit 3), else 0
 *   36  where    where its bytes wait until the program loads them: the name
 *                of an asset (bit 4) or the index of a section (bit 5)
 *   40  offset   where they begin in that asset or section
 *   44  count    how many they are
 *   48  with     the name of the segment or the region that it came with
 *                (bit 7), else 0. A segment's name is that of its section
 *
 * The bits of word 24:
 *
 *   bit 0    1   words 16 and 20 are addresses in XRAM: a region of XRAM, a
 *                region in it, and an overlay in either
 *   bit 1    2   of an overlay: the ROM loads bytes of it, or of what is in
 *                it, with the program. Those are the ones of its sections
 *                without the flag 0x20000000. The program loads the others
 *   bit 2    4   it has a loaded=: it is there while the byte at word 28 is
 *                not zero
 *   bit 3    8   and that is while the byte equals word 32
 *   bit 4   16   its bytes wait in the asset that word 36 names
 *   bit 5   32   its bytes wait in the section with the index of word 36
 *   bit 6   64   that section is in XRAM
 *   bit 7  128   of an overlay: it came with the place that word 48 names
 *   bit 8  256   that place is a region, and without this bit a segment
 *   bit 9  512   the byte at word 28 is in XRAM
 *
 * Bits 4 and 5 are never both set. With neither, no one place has all the
 * bytes.
 *
 * Nothing tells the emulator that a program loaded an overlay, so it looks:
 *
 *   - One inside another is looked for only while that one is there.
 *   - With loaded=, the byte decides.
 *   - One that came with a segment or a region is there from when its bytes
 *     are, once each time the overlay around it arrives, or once in all for
 *     one that the ROM loads. When most of its bytes are no longer in memory
 *     it is gone until then.
 *   - Any other is there while most of its bytes are in memory. Code that
 *     modifies itself changes few bytes, and another overlay is different
 *     in most.
 *   - Most of its bytes are most of them all, or most of those that the ROM
 *     loads: the program loads the others later, or never. Those of one in it
 *     tell of it too. When neither has bytes, the loaded= of the one in it does.
 *   - Two that are in the same overlay, or in none, take turns if a segment in
 *     one meets a segment in the other. They cannot both be there if bytes of
 *     one are where the other has bytes or room. Room that meets room tells of
 *     nothing. So one in a region inside a region takes turns with the others
 *     of the inner region, and is there together with one elsewhere in the
 *     outer region. Two in one region are the same, whichever overlays they are
 *     of: a region of XRAM has the tables of each dialect. The one that stays
 *     has a byte that says so. Else it is the one that came later, if their
 *     bytes do not meet: one has only room where the other has bytes, so both
 *     have all of them. Of two that one look found, what the program loads came
 *     after what the ROM loads. Else it is the one more like memory. So one
 *     that came with a place is not there while the byte of another says that
 *     this one has its place.
 *
 * While the debugger or the profiler is on, bus.c reports each write, which keeps
 * the number of bytes that are the same true without another look at them all.
 */

#ifndef _CORE_DAP_OVERLAY_H_
#define _CORE_DAP_OVERLAY_H_

#include "core/dap/dwarf_elf.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OVERLAY_NONE -1 /* what is not in an overlay */

typedef struct
{
    uint8_t *bytes;
    uint16_t addr;
    uint32_t size;
    bool rom; /* the ROM loads it with the program */
    bool xram;
} overlay_part_t;

/* Where the bytes of an overlay or a region wait until the program loads them. */
typedef enum
{
    OVERLAY_WAITS_UNKNOWN, /* no one place has them all */
    OVERLAY_WAITS_ASSET,
    OVERLAY_WAITS_SECTION,
} overlay_waits_kind_t;

typedef struct
{
    overlay_waits_kind_t kind;
    char *in;  /* the name of the asset or of the section */
    bool xram; /* that section is in XRAM */
    uint32_t offset, count;
    uint16_t addr; /* of the first of them, in a section */
} overlay_waits_t;

/* What became of an overlay that came with a segment or a region. */
typedef enum
{
    OVERLAY_CAME_WAITING, /* its bytes were not seen yet */
    OVERLAY_CAME_THERE,
    OVERLAY_CAME_GONE, /* until what it came with arrives again */
} overlay_came_t;

/* What is known of the bytes of an overlay that are the same in memory. */
typedef enum
{
    OVERLAY_COUNT_STALE, /* nothing */
    OVERLAY_COUNT_EXACT, /* same is how many */
    OVERLAY_COUNT_SHORT, /* too few for it to be there */
} overlay_count_t;

typedef struct
{
    char *name;       /* its path: dialect5.sound */
    const char *last; /* the last name of the path: sound */
    int parent;       /* the overlay that it is in, or OVERLAY_NONE */
    int region;       /* the region that it is in, or -1 */
    int depth;        /* how many overlays are around it */
    bool xram;        /* start and end are in XRAM */
    bool part_xram;   /* it has bytes in XRAM */
    uint32_t start, end;
    bool loaded; /* as of the last look */

    bool tested; /* it has a loaded=, and the byte at test_addr decides */
    bool equals; /* it is there while that byte is test_value, else while it is not 0 */
    bool test_xram; /* that byte is in XRAM */
    uint16_t test_addr;
    uint8_t test_value;

    char *with;       /* the segment or the region that it came with, or NULL */
    bool with_region; /* that is a region */
    overlay_came_t came;
    uint32_t arrived; /* how many times it came to be there */
    uint32_t arrival; /* which arrival of its parent came is about */

    overlay_waits_t waits;

    uint32_t size, same; /* its bytes, and how many of them are in memory */
    uint32_t rom_size, rom_same; /* of those that the ROM loads */
    bool tells;          /* its bytes, or its loaded=, tell of an overlay around it too */
    uint32_t since[2];   /* the look that found most of what the ROM loads of it, and of what the
                          * program loads, while that told that it is there; 0: it did not */
    overlay_count_t count;
    uint64_t compared_ns; /* how long its bytes took to compare, in the looks that were timed */
    bool maybe, settled; /* while a look chooses among those that meet */
    uint32_t unit, cie;  /* where it begins in .debug_info and .debug_frame */
    overlay_part_t *parts;
    int nparts;
} overlay_t;

typedef struct
{
    char *name;       /* its path: dialect5.frames */
    const char *last; /* frames */
    int overlay;      /* the overlay that it is in, or OVERLAY_NONE */
    int region;       /* the region that it is in, or -1 */
    bool xram;
    uint32_t start, end;
    overlay_waits_t waits;
} overlay_region_t;

#define OVERLAY_SEEN_BYTES 1 /* an overlay can be at the address */
#define OVERLAY_SEEN_TEST 2  /* the byte there tells whether one is loaded */

/* What was seen of RAM. */
typedef struct
{
    bool behind;  /* RAM changed with no report of it */
    bool changed; /* a byte did, and loaded does not follow it yet */
    uint32_t looks; /* how many there were */
    uint8_t marks[0x10000]; /* OVERLAY_SEEN_ of each address */
    uint8_t ram[0x10000];   /* as of the last look or report */
} overlays_seen_t;

typedef struct
{
    overlay_t *at;
    int count;
    overlay_region_t *regions;
    int nregions;
    int depth;           /* of the deepest overlay */
    bool xram;           /* an overlay or the byte of one is in XRAM, where no write is reported */
    uint8_t *touches;    /* of each two, count times count, how they meet: TOUCH_ of overlay.c */
    int16_t *of_section; /* the overlay of each section */
    bool *in_xram;       /* whether each section is in XRAM */
    char **region_of;    /* the region of each section, NULL for none */
    int nsections;
    overlays_seen_t *seen; /* NULL without overlays */
    uint64_t (*clock)(void); /* of a look that is timed, in nanoseconds; NULL in any other */
} overlays_t;

void overlays_load(overlays_t *ov, const elf_image *im);
void overlays_free(overlays_t *ov);

/* The overlay that a unit, a CIE or a section belongs to, or OVERLAY_NONE. */
int overlays_of_unit(const overlays_t *ov, uint32_t offset);
int overlays_of_cie(const overlays_t *ov, uint32_t offset);
int overlays_of_section(const overlays_t *ov, int section);
const char *overlays_region_of_section(const overlays_t *ov, int section);

/* Whether the addresses of a section are of XRAM. */
bool overlays_section_in_xram(const overlays_t *ov, int section);

/* The overlay with a path, or OVERLAY_NONE. */
int overlays_find(const overlays_t *ov, const char *name, size_t len);

/* Whether an overlay is another one or inside it. */
bool overlays_within(const overlays_t *ov, int overlay, int outer);

/* Finds out what is loaded, from the memory as it is. It costs nothing when
 * every write was reported and none changed a byte of an overlay or a byte
 * that tells of one. */
void overlays_look(overlays_t *ov, const uint8_t *ram, const uint8_t *xram);

/* The same, and each overlay whose bytes are compared has the time that took
 * added to its compared_ns, by a clock that gives nanoseconds. */
void overlays_look_timed(overlays_t *ov, const uint8_t *ram, const uint8_t *xram, uint64_t (*clock)(void));

/* The same from the writes that were reported alone, and without XRAM. It
 * costs nothing when none of them changed such a byte. */
void overlays_look_reported(overlays_t *ov, const uint8_t *ram, const uint8_t *xram);

/* Whether two overlays cannot both be there, themselves or because of the
 * overlays around them: the two dialects, and a group of one dialect and a
 * group of the other. */
bool overlays_take_turns(const overlays_t *ov, int a, int b);

/* The overlay that is loaded at an address of RAM, or OVERLAY_NONE. */
int overlays_at(const overlays_t *ov, uint16_t addr);
bool overlay_covers(const overlay_t *o, uint16_t addr);

/* Whether an address of RAM is where overlays have their bytes and the bytes
 * of none that is loaded are: what is there now is of no part of the program. */
bool overlays_vacant(const overlays_t *ov, uint16_t addr);

/* The same, for code that runs at pc. It does not look at XRAM. */
void overlays_look_at(overlays_t *ov, uint16_t pc, const uint8_t *ram, const uint8_t *xram);

/* The overlay that is loaded where another one would be, or OVERLAY_NONE. */
int overlays_instead(const overlays_t *ov, int overlay);

/* A write to RAM, and that there were some which nobody reports. */
void overlays_wrote(const overlays_t *ov, uint16_t addr, uint8_t data);
static inline void overlays_unseen(const overlays_t *ov)
{
    if (ov->seen)
        ov->seen->behind = true;
}

/* The machine starts over or is another one: memory is not what was seen,
 * and what came with a place can come again. */
void overlays_restart(const overlays_t *ov);

/* Whether an overlay can be at an address of RAM. */
static inline bool overlays_shared(const overlays_t *ov, uint16_t addr)
{
    return ov->seen && (ov->seen->marks[addr] & OVERLAY_SEEN_BYTES);
}

/* Whether what is in an overlay, or in none, is in memory. */
static inline bool overlays_visible(const overlays_t *ov, int overlay)
{
    return overlay < 0 || ov->at[overlay].loaded;
}

#endif /* _CORE_DAP_OVERLAY_H_ */
