/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_CLASS_H_
#define _HOST_SOKOL_CLI_CLASS_H_

#include "host/sokol/cli/value.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* The classes of the script language: what the bytes at a symbol are worth, and the
 * bytes of a value. A class is a type of the program's ELF file, of assembly or of C,
 * or one that an expression makes, as uint8 * 4.
 *
 * A number is a number, an array is a list, and a struct is a tuple, which has the
 * names of its parts too. A union is a tuple of all its parts, each as the same bytes
 * have it. A part that is no number, as a float, is None. */

/* The name of a class, as an expression has it: uint8, Enemy * 3. */
const char *class_text(value_pool_t *pool, const dtype_t *type);

/* The class of a part of a struct or a union, and its name. NULL past the last. */
const dtype_t *class_field(const dtype_t *type, size_t index, const char **name);

/* Whether a type says more than a size. */
bool class_known(const dtype_t *type);
bool class_same(const dtype_t *a, const dtype_t *b);

/* uint8 to uint64 and int8 to int64, or NULL. */
const dtype_t *class_number(const char *name, size_t len);

/* So many of a class, one after the other. */
const dtype_t *class_several(value_pool_t *pool, const dtype_t *type, size_t count);

/* *v = *v * count. An array has that many times its elements: uint8 * 2 * 3 is uint8 * 6. */
value_status_t class_array(value_pool_t *pool, value_t *v, const value_t *count);

/* *v = (*v)(args): a value, or a list of them from one list. */
value_status_t class_call(value_pool_t *pool, value_t *v, const value_t *args, size_t count);

/* *v = (*v)[index] and *v = (*v).name of a symbol, and of the offset of a part of a
 * class. The second is of a class and of a tuple too, and false without that part. */
value_status_t class_element(value_pool_t *pool, value_t *v, const value_t *index);
bool class_part(value_pool_t *pool, value_t *v, const char *name, size_t len);

/* How many bytes a value or a symbol has. False when nothing tells. */
bool class_size(const value_t *v, uint32_t *size);

/* Where the bytes of a value are. there is false for those that are nowhere, and a
 * failure is for a write of them. */
typedef struct class_bytes
{
    bool (*there)(const struct class_bytes *at, uint32_t offset, uint32_t size);
    void (*get)(const struct class_bytes *at, uint32_t offset, uint32_t size, uint8_t *data);
    void (*put)(const struct class_bytes *at, uint32_t offset, uint32_t size, const uint8_t *data);
    const value_t *symbol;
    uint8_t *data;
    bool bus;
} class_bytes_t;

/* Fails when all of it would be None. */
value_status_t class_read(value_pool_t *pool, const class_bytes_t *at, const dtype_t *type, value_t *out);

/* Nothing is written unless all of it can be. */
value_status_t class_write(value_pool_t *pool, const class_bytes_t *at, const dtype_t *type, const value_t *v);

#ifdef __cplusplus
}
#endif

#endif /* _HOST_SOKOL_CLI_CLASS_H_ */
