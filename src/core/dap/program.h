/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * What is known about the program that runs, from the ELF file beside its ROM:
 * its names, source lines, variables, call frames and overlays. The scripts, the
 * debug adapter, the memory map and the profiler all ask here. llvm-mos and
 * rp6asm.py write such a file, and rp6502.py makes one of what cc65 writes.
 *
 * An address means what is there now: what is in an overlay that is not loaded is
 * not found by it. Call with the machine held.
 */

#ifndef _CORE_DAP_PROGRAM_H_
#define _CORE_DAP_PROGRAM_H_

#include "core/dap/dwarf_frame.h"
#include "core/dap/dwarf_info.h"
#include "core/dap/dwarf_line.h"
#include "core/dap/overlay.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Opens the ELF file, or the one beside a ROM: the same path with .elf. False
 * when there is none, and then nothing is known. What was open is closed, and
 * the breakpoints go where the program that is open now has them
 * (dbg_program_opened). */
bool program_open(const char *elf_path);
bool program_open_beside(const char *rom_path);
void program_close(void);

/* Another number after each open and close. */
unsigned program_generation(void);

/* Whether rp6asm.py made the program, for which the editor has the script language. */
bool program_rp6asm(void);

/* NULL when the file has no such thing. */
const dwarf_info_t *program_info(void);
const dwarf_line_t *program_lines(void);
const dwarf_frame_t *program_frames(void);
const overlays_t *program_overlays(void);

/* Finds out which overlays are loaded, from memory. The second is for code that
 * runs at pc, and costs little when nothing changed. */
void program_look(void);
void program_look_at(uint16_t pc);

/* The first of them, with the time that the bytes of each overlay took to
 * compare added to its compared_ns, by a clock that gives nanoseconds. */
void program_look_timed(uint64_t (*clock)(void));

/* The same from the writes that the machine reported alone, for what is asked
 * before each instruction. */
void program_look_reported(void);

/* The path of the ELF file that is open, or NULL. */
const char *program_path(void);

/* Where a source file is now: path gets the name that the ELF file has for it
 * when that is a file, and else, for a name in a directory of the build, the
 * rest of it from the directory of the ELF file or from one of the few above
 * it. So a project that was moved or copied still has its sources. False when
 * there is no such file, and path is then the name. */
bool program_source(const char *file, char *path, size_t size);

/* Whether that file was written after the ELF file, so that its lines may not
 * be the ones the program was made from. */
bool program_source_changed(const char *file);

/* What the ELF file says about an address of 6502 RAM, as memory is now. Where
 * an overlay is loaded, it is what that overlay has there. */
typedef struct
{
    const char *label;  /* a symbol that is this address; NULL for none */
    const char *base;   /* the symbol at or before it that it belongs to; NULL for none */
    uint32_t offset;    /* how far past base */
    bool function;      /* base is a function */
    uint32_t size;      /* of label; 0 when it is not known */
    const dtype_t *type; /* of label; NULL when it is not known */
    const char *file;   /* the source line of its instruction; NULL for none */
    int line;
    bool starts;        /* that line's first instruction is here */
    const char *decl_file; /* the source line that defines label; NULL for unknown */
    int decl_line;
    const char *section; /* NULL for none */
    int overlay;        /* OVERLAY_NONE when it is in none */
} program_where_t;
void program_where(uint16_t addr, program_where_t *out);

/* The name of an address of RAM as the source of an overlay has it: of the
 * symbols there, one of the innermost overlay around it that has any, without
 * the path of that overlay. NULL for none. */
const char *program_name_in(int overlay, uint16_t addr);

/* What the ELF file says about an address of XRAM, as memory is now: its
 * segment, its overlay and its names, as program_where has them. No
 * instruction is there, so it has no line and is in no function. */
void program_where_xram(uint16_t addr, program_where_t *out);

/* What a name is asked for. */
typedef enum
{
    PROGRAM_VALUE,
    PROGRAM_SIZE,
    PROGRAM_LEN, /* of an array */
    PROGRAM_ADDRESS,
    PROGRAM_NAME, /* the value, and what else is known about it */
} program_form_t;

typedef struct
{
    int64_t value;
    bool address; /* it is an address in a memory that is known */
    bool xram;
    int overlay;

    /* For PROGRAM_NAME. A variable that the compiler took apart has no value. */
    bool has_value;
    bool define;
    bool function;
    const dtype_t *type; /* NULL when it is not known */
    const char *made;    /* "segment", "overlay" or "region", for a name of one; else NULL */
    bool has_size;
    uint32_t size;       /* 0 when it is not known */
    dwarf_place_t place; /* of a type: the value begins at offset in it */
    uint32_t offset;
} program_value_t;

/* Looks up a name. A . leads to a part of a struct, and .size is a size. A number in [ ]
 * leads to an element of an array, as scores[1] and balls[2].speed, and a negative one
 * counts from its end. What is in an overlay with a block has the path of that before
 * it, as dialect5.LINNUM, whatever is loaded. Without the path it is the one in what is
 * loaded now. On a failure why says why, with the words of Symbols in rp6502.py. */
bool program_look_up(program_form_t form, const char *text, size_t len,
                     program_value_t *out, char *why, size_t why_size);

/* Whether the program has the name, whatever is loaded: of anything, or before a . that
 * leads to something. */
bool program_has(const char *text, size_t len);

/* Where a name is, in RAM or in XRAM. */
typedef struct
{
    uint16_t addr;
    bool xram;
    int overlay;   /* OVERLAY_NONE when it is in none */
    uint32_t size; /* 1 when it is not known */
} program_place_t;

/* The places that a name means. A name without a path that only overlays
 * which take turns have is in each of them, loaded or not, and where it is in
 * the ones that are loaded comes first: ov_on of both dialects. Any other name
 * has the one place that program_look_up gives it. Returns how many of out[] it
 * set, up to max. 0 for what is no address, with why from program_look_up,
 * which is empty for a name that is something else. */
int program_places(const char *text, size_t len, program_place_t *out, int max, char *why, size_t why_size);

#endif /* _CORE_DAP_PROGRAM_H_ */
