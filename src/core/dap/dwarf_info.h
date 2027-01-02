/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A reader for the .debug_info of an llvm-mos ELF: which C variables are
 * visible at an address, where they live, and what their types are. It
 * understands only 32-bit DWARF5, which is what llvm-mos emits,
 * and the addresses it reports are 6502 addresses.
 *
 * A location is an address or DW_OP_piece parts that each have one, as the
 * compiler may keep the members of a struct apart. A global or a static is
 * DW_OP_addr with an absolute address, or DW_OP_addrx with an index into
 * .debug_addr. A local is DW_OP_fbreg with an offset from the frame base, which
 * llvm-mos gives as DW_OP_regx RS0, the soft stack pointer, or RS15. With
 * optimization a local is in registers: an imaginary one, RCn or RSn, is memory
 * in zero page, and A, X and Y are not. A location list of .debug_loclists has
 * a location for each range of the program counter. DW_OP_stack_value after a
 * constant, and DW_AT_const_value, are a value that is in no memory. Any other
 * location that computes a value is not read.
 */

#ifndef _CORE_DAP_DWARF_INFO_H_
#define _CORE_DAP_DWARF_INFO_H_

#include "core/dap/overlay.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct dwarf_info dwarf_info_t;
typedef struct dtype dtype_t; /* owned by dwarf_info_t */

/* ov tells what is in which overlay, and stays with the caller. A pc means what is
 * loaded there now. */
dwarf_info_t *dwarf_info_load(const elf_image *im, const overlays_t *ov);
void dwarf_info_free(dwarf_info_t *di);

/* Where a variable is. count is 0 for one that is gone. */
typedef struct
{
    const struct dwarf_piece *pieces; /* owned by di */
    int count;
    uint16_t base; /* the frame base of a local */
    /* Of a local: its frame is the one that runs, so the registers are its
     * own, and axy is what A, X and Y hold. The registers of a caller are not
     * known. */
    bool running;
    uint8_t axy[3];
} dwarf_place_t;

/* The address of size bytes at an offset. False when they are not all in
 * memory, one after the other. */
bool dwarf_place_at(const dwarf_place_t *p, uint32_t offset, uint32_t size, uint16_t *addr);

/* Whether one of the size bytes at an offset is in a register of a frame that
 * does not run. */
bool dwarf_place_in_caller(const dwarf_place_t *p, uint32_t offset, uint32_t size);

/* The size bytes at an offset, wherever each is: in memory, in A, X or Y, or a
 * constant. False when one of them is not known. */
bool dwarf_place_read(const dwarf_place_t *p, uint32_t offset, uint32_t size,
                      uint8_t (*readmem)(uint16_t addr), uint8_t *out);

typedef struct
{
    const char *name; /* owned by di */
    uint16_t addr;
    const dtype_t *type; /* NULL when the DIE carries no DW_AT_type */
    /* False when it is not in memory as its type says. A global may have been
     * optimized out or split; a local is more often unresolvable because its
     * frame base could not be reconstructed. */
    bool addr_ok;
    dwarf_place_t place;
    bool xram;
    int overlay;
} dwarf_var_t;

/* Every compilation unit's variables, which are the globals and the file
 * statics. Those of an overlay are here too, loaded or not. */
const dwarf_var_t *dwarf_info_globals(const dwarf_info_t *di, int *count);

/* A name that a script or an expression can use. */
typedef enum
{
    DWARF_NAME_ADDRESS, /* a variable, a function, a label */
    DWARF_NAME_DEFINE,  /* a #define of C or a constant of assembly */
    DWARF_NAME_TYPE,    /* a struct or a union */
} dwarf_name_kind_t;
typedef struct
{
    const char *name;
    const char *path; /* the source from the project folder; NULL for the whole program */
    dwarf_name_kind_t kind;
    int64_t value;
    bool has_value; /* false for what is not in the linked program, or not as its type says */
    dwarf_place_t place; /* of a variable */
    bool number; /* an equate of assembly, which can be an address in any memory; not a register __rcN of llvm-mos */
    bool function;
    bool xram;
    int overlay;
    uint32_t size; /* what the symbol table says, for a name without a type */
    bool made;       /* rp6asm.py made it for a segment, a region or an overlay */
    bool artificial; /* another name for a place that has one */
    bool sized;      /* rp6asm.py says how many bytes a place in the code is */
    uint32_t extent; /* and how many */
    const dtype_t *type;
    const char *file; /* where the source defines it, as dwarf_line_addr_to_src names a file; NULL for unknown */
    int line;         /* 1-based; 0 for unknown */
} dwarf_name_t;

/* Whether rp6asm.py made the program. */
bool dwarf_info_rp6asm(const dwarf_info_t *di);

/* All of them, sorted by name and path. */
const dwarf_name_t *dwarf_info_names(const dwarf_info_t *di, int *count);

/* The overlay of the line table at an offset of .debug_line, and whether address 0
 * there means code that the linker dropped. */
int dwarf_info_line_owner(const dwarf_info_t *di, uint32_t lines, bool *zero_is_gone);

/* The locals and parameters whose function and whose lexical block both cover
 * pc. Pass base_ok false when the frame base is not known: the locals held at an offset from it are then
 * reported unresolvable, while the statics among them still resolve. axy is
 * what A, X and Y hold when the frame is the one that runs, and NULL for a
 * caller. One with a location list is where the list says for pc, and gone
 * where it says nothing. */
int dwarf_info_locals(const dwarf_info_t *di, uint16_t pc, uint16_t frame_base,
                      bool base_ok, const uint8_t *axy, dwarf_var_t *out, int max);

/* The n of the register RSn that the frame base of the function at pc is offset
 * from: 0, or 15 with a variable-sized array. -1 when no function of the ELF is
 * there. In a program of cc65, RS0 is c_sp. */
int dwarf_info_frame_reg(const dwarf_info_t *di, uint16_t pc, int32_t *offset);

/* Whether the function at pc has no parameters. A function of cc65 then leaves
 * c_sp for its caller as it was. */
bool dwarf_info_no_parameters(const dwarf_info_t *di, uint16_t pc);

/* What RSn holds now. It is the zero-page pair rc[2n] and rc[2n+1], at the
 * linker's __rc(2n) symbol, or at 2n without that symbol. */
uint16_t dwarf_info_rs(const dwarf_info_t *di, int n, uint8_t (*readmem)(uint16_t addr));

typedef enum
{
    DW_KIND_VOID,
    DW_KIND_BASE,    /* see dwarf_type_encoding for which base type */
    DW_KIND_POINTER,
    DW_KIND_ARRAY,
    DW_KIND_STRUCT,
    DW_KIND_UNION,
    DW_KIND_ENUM,
    DW_KIND_FUNC,
    DW_KIND_UNKNOWN,
} dw_kind_t;

enum
{
    DW_ATE_address = 0x01,
    DW_ATE_boolean = 0x02,
    DW_ATE_float = 0x04,
    DW_ATE_signed = 0x05,
    DW_ATE_signed_char = 0x06,
    DW_ATE_unsigned = 0x07,
    DW_ATE_unsigned_char = 0x08,
};

dw_kind_t dwarf_type_kind(const dtype_t *t);
uint32_t dwarf_type_size(const dtype_t *t);    /* in bytes, 0 when unknown */
uint32_t dwarf_type_extent(const dtype_t *t);  /* the same, but for a bit field the bytes that it is in */
/* The size, where an array without elements has 0. False when it is not known, as that of
 * an array without a count. */
bool dwarf_type_measure(const dtype_t *t, uint32_t *size);
/* The bits of a bit field and where they begin in its first byte, or 0 for any other type. */
int dwarf_type_bits(const dtype_t *t, int *at);
/* Whether only the size of a type is known. rp6502.py makes byte, word and dword of the
 * sizes of cc65, and a struct without members of a struct of cc65. No compiler has a base
 * type with such a name. */
bool dwarf_type_only_size(const dtype_t *t);
const char *dwarf_type_name(const dtype_t *t); /* built for display, such as "char [256]" */
const char *dwarf_type_plain(const dtype_t *t); /* the same with a struct, a union and an enum by its name alone */
int dwarf_type_encoding(const dtype_t *t);     /* a DW_ATE_ for DW_KIND_BASE, else 0 */

/* DW_KIND_POINTER, with NULL for a pointer to void. */
const dtype_t *dwarf_type_pointee(const dtype_t *t);

/* DW_KIND_ARRAY. count is of all dimensions together. */
const dtype_t *dwarf_type_element(const dtype_t *t, uint32_t *count);
bool dwarf_type_count(const dtype_t *t, uint32_t *count); /* of the first dimension; false when it is not known */
const dtype_t *dwarf_type_row(const dtype_t *t); /* what [0] has, which is an array for one of more dimensions */

/* DW_KIND_STRUCT and DW_KIND_UNION. */
int dwarf_type_member_count(const dtype_t *t);
bool dwarf_type_member(const dtype_t *t, int i, const char **name,
                       uint32_t *offset, const dtype_t **type);
/* The member with a name. Those of a struct or union without a name count. */
bool dwarf_type_find(const dtype_t *t, const char *name, size_t len,
                     uint32_t *offset, const dtype_t **type);

/* DW_KIND_ENUM: the name of the enumerator with this value, or NULL. */
const char *dwarf_type_enum_name(const dtype_t *t, int64_t value);

/* The number of 1 to 8 bytes: uint8 to uint64, int8 to int64. */
const dtype_t *dwarf_type_number(int size, bool is_signed);

/* count of row, one after the other. room gives the memory for it, where it stays. */
const dtype_t *dwarf_type_array(const dtype_t *row, uint32_t count, void *(*room)(void *user, size_t size), void *user);

#endif /* _CORE_DAP_DWARF_INFO_H_ */
