/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A reader for the .debug_line section of an llvm-mos ELF. It understands only
 * 32-bit DWARF5, which is what llvm-mos emits. The addresses in
 * the table are 6502 load addresses, so they compare directly against the PC.
 */

#ifndef _CORE_DAP_DWARF_LINE_H_
#define _CORE_DAP_DWARF_LINE_H_

#include "core/dap/overlay.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct dwarf_line dwarf_line_t;

/* ov tells what is in which overlay, and stays with the caller. An address means
 * what is loaded there now. owner gives the overlay of the line table at an
 * offset of .debug_line, and whether address 0 there means code that is gone. */
dwarf_line_t *dwarf_line_load(const elf_image *im, const overlays_t *ov,
                              int (*owner)(void *user, uint32_t offset, bool *zero_is_gone), void *user);
void dwarf_line_free(dwarf_line_t *dl);

/* The file is the DWARF directory entry joined to the file name, so it is
 * relative when that entry is. A name that is a whole path is that path, and
 * nothing is joined to it. It is owned by dl, and the line is 1-based. */
bool dwarf_line_addr_to_src(const dwarf_line_t *dl, uint16_t addr,
                            const char **file, int *line);

/* The files of the line table at an offset of .debug_line, which is what the
 * DW_AT_stmt_list of a unit gives. files[n] is the one that the table numbers n,
 * as a DW_AT_decl_file of that unit does, in the form that dwarf_line_addr_to_src
 * gives it, or NULL. keep copies a path for the caller. Returns how many of
 * files[] it set, up to max. */
int dwarf_line_files(const elf_image *im, uint32_t offset, const char **files, int max,
                     const char *(*keep)(void *user, const char *path), void *user);

/* The directories that the names of the files were joined to: the one that
 * the compiler ran in, and those it was told of. They are owned by dl. Returns
 * how many of dirs[] it set, up to max. */
int dwarf_line_dirs(const dwarf_line_t *dl, const char **dirs, int max);

/* A line with no code binds forward to the next line that has some, so
 * bound_line reports the line actually bound. A whole-component path suffix
 * match wins over a basename-only one, which is what tells a/util.c from
 * b/util.c. overlay is the one that the line is in, loaded or not: of a
 * source that is in several, the one that is loaded now, else the first. */
bool dwarf_line_src_to_addr(const dwarf_line_t *dl, const char *file, int line,
                            uint16_t *addr, int *overlay, int *bound_line);

/* Where a line that has code is in each overlay that has it, loaded or not,
 * and in none: its lowest address there. The file is matched as above.
 * Returns how many of addrs[] and overlays[] it set, up to max. */
int dwarf_line_src_places(const dwarf_line_t *dl, const char *file, int line,
                          uint16_t *addrs, int *overlays, int max);

/* Each row of the line table that begins a line, loaded or not: i counts from
 * 0, and false is past the last. A row that ends a run of code has no file. */
bool dwarf_line_row(const dwarf_line_t *dl, size_t i, const char **file, int *line, uint16_t *addr, int *overlay);

/* The last .symtab STT_FUNC symbol at or below addr, owned by dl, or NULL. It
 * is accepted when addr falls within the symbol's size, or when that size is
 * zero, because zero means unknown rather than empty. */
const char *dwarf_line_addr_to_func(const dwarf_line_t *dl, uint16_t addr);

/* Whether a line of source begins at addr, among what is loaded: its first
 * instruction is there. */
bool dwarf_line_starts(const dwarf_line_t *dl, uint16_t addr);

bool dwarf_line_func_addr(const dwarf_line_t *dl, const char *name, uint16_t *addr, int *overlay);

/* The same two for what is in one overlay, or in none, loaded or not. */
bool dwarf_line_src_in(const dwarf_line_t *dl, uint16_t addr, int overlay, const char **file, int *line);
const char *dwarf_line_func_in(const dwarf_line_t *dl, uint16_t addr, int overlay);

/* Where the body of the function at addr begins, when llvm-mos says so: its
 * locals are there only then. addr itself for anything else. */
uint16_t dwarf_line_after_prologue(const dwarf_line_t *dl, uint16_t addr, int overlay);

/* An ELF section that is a segment of RAM or of XRAM, or one run of bytes or
 * of room in it, for the memory map view. One of each memory can have the same
 * name and the same address. */
typedef struct
{
    const char *name; /* owned by dl */
    bool xram;        /* addr is an address of XRAM */
    uint16_t addr;
    uint32_t size;
    const char *init;   /* rom, bytes or none, as overlay.h has it */
    int overlay;
    const char *region; /* owned by dl; NULL for none */
} dwarf_section_t;

int dwarf_line_sections(const dwarf_line_t *dl, dwarf_section_t *out, int max);

#endif /* _CORE_DAP_DWARF_LINE_H_ */
