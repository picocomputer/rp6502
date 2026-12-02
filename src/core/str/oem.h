/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_STR_OEM_H_
#define _CORE_STR_OEM_H_

/* The OEM driver manages IBM/DOS style code pages, which the RP6502-VGA
 * display, FatFs, and keyboards all render or read text in. */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "core/sys/sst.h"
#include <stdbool.h>

#ifndef __printflike
#ifdef __GNUC__
#define __printflike(a, b) __attribute__((__format__(__printf__, a, b)))
#else
#define __printflike(a, b)
#endif
#endif

void oem_init(void);
/* After a failed load, puts the configured code page back in all three
 * places it is kept: the page in force, the filesystem's and the font's. */
void oem_reset(void);
/* Puts back the configured code page if a program changed it. */
void oem_restore_code_page(void);

// Sets the code page in force, without saving it to config. Returns false,
// and changes nothing, for a code page that the tables do not have.
bool oem_set_code_page_run(uint16_t cp);
uint16_t oem_get_code_page_run(void);

/* The code page that oem_restore_code_page puts in force, which the next ROM
 * starts with, whatever page a running program has selected. */
uint16_t oem_get_code_page_restore(void);

bool oem_check_code_page(uint16_t *v);
void oem_apply_code_page(uint16_t cp, bool changed);
int oem_code_page_response(char *buf, size_t buf_size, int state, unsigned width);
bool oem_is_auto(void);

void oem_locale_changed(uint16_t cp);

/* A character that the code page in force cannot represent becomes 0x7F when
 * converted to OEM and U+FFFD when converted to Unicode. */

unsigned char oem_from_codepoint(uint32_t cp);

// One UTF-8 sequence -> one OEM byte; advances *p; returns 0 at the NUL
unsigned char oem_from_utf8_next(const char **p);

// One OEM byte -> UTF-8 in dst (at most 3 bytes, no NUL); returns the count
int oem_to_utf8_char(unsigned char b, char *dst);

// Whole strings; snprintf-style return of the untruncated length
size_t oem_to_utf8(const char *s, char *dst, size_t dstsz);
size_t oem_from_utf8(const char *u8, char *dst, size_t dstsz);

/* Whether every character of a string has a representation, so converting it
 * gives back the same string rather than one with substitutions in it. A
 * substituted character in a filename is a different name, and opens a
 * different file or none. */
bool oem_maps_utf8(const char *u8);  // host UTF-8 -> the code page
bool oem_maps_wide(const uint16_t *w); // host UTF-16 -> the code page
bool oem_maps_oem(const char *s);      // the code page -> Unicode

/* UTF-16 strings. oem_to_wide returns the units written, and oem_from_wide
 * and oem_from_wide_n return the untruncated length, as snprintf does. */
int oem_to_wide(const char *s, uint16_t *w, int wcount);
size_t oem_from_wide(const uint16_t *w, char *dst, size_t dstsz);
size_t oem_from_wide_n(const uint16_t *w, size_t wlen, char *dst, size_t dstsz);

/* snprintf for UTF-8 source text destined for the code page: format, then
 * convert. The conversion only ever contracts, because a multi-byte sequence
 * becomes one OEM byte, so it runs in place and needs no scratch buffer.
 * Returns the converted length of what was written, not snprintf's
 * untruncated length, so it cannot report truncation. Converting in place
 * rules out snprintf's measure-with-a-null-buffer idiom: dst must be a real
 * buffer and dst_size at least one. */
__printflike(3, 4) int oem_snprintf(char *dst, size_t dst_size,
                                    const char *utf8_fmt, ...);
int oem_vsnprintf(char *dst, size_t dst_size, const char *utf8_fmt, va_list va);

/* This driver's setting; see core/sys/config.h. */
#define OEM_CONFIG_CODE_PAGE CONFIG_INT(S, oem, code_page, uint16_t, 0, \
    oem_check_code_page, oem_apply_code_page, STR_CP, oem_code_page_response, \
    STR_HELP_SET_CP, NULL)
#define OEM_DRIVER DRIVER(                                  \
    INIT(oem_init)                                          \
    RESET(oem_reset)                                        \
    OEM_CONFIG_CODE_PAGE)

/* The code page the filesystem was given, oem_fs_code_page. It is a driver
 * of its own because a savestate's load must give it back before the rows
 * that reopen what is open on a FatFs drive, whose names are in that page,
 * while OEM_DRIVER's init must follow FONT_DRIVER's. The oem.c a machine
 * links keeps it. */
extern const sst_table_t oem_fs_sst;

#define OEM_FS_DRIVER DRIVER(                               \
    SST("OEM_", oem_fs))

#endif /* _CORE_STR_OEM_H_ */
