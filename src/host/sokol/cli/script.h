/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_SCRIPT_H_
#define _HOST_SOKOL_CLI_SCRIPT_H_

#include "host/sokol/cli/value.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The script language: each line is a command, an assignment or an expression,
 * which reads and works the machine as its user and its 6502 do. The lines come from
 * a file, from a program at the other end of stdin, or from a debugger.
 *
 * A file prints its values and ends at the first line that fails: that says where, and
 * what the program printed that nothing used follows on stdout. On stdin each line is
 * answered, once it is finished, with a line on stdout: `ok` and the value, or `fail` and
 * the reason, both as literals of Python. A failure ends nothing there. A value is always
 * as Python writes it, but for a symbol alone: that is the object where a person
 * reads it, and its address on stdin.
 *
 * script.c has the lines and the commands, expr.c, value.c and class.c the language, and
 * memory.c, names.c, status.c, devices.c and capture.c what it reads and sets. */

/* What a command, an operator and the rest are, for --help. Printed here rather than
 * in cli.c because cli.c is also linked without script.c. */
void script_usage(FILE *out);

/* How RAM and XRAM were filled, for status: one byte, or a random fill from
 * memseed. */
void script_set_memory(bool memfill_set, uint8_t memfill, uint32_t memseed);

/* Opens a script, or stdin for "-", with the names from the ELF file beside rom. The
 * machine waits for each line. */
bool script_load(const char *path, const char *rom);

/* Loaded is true once script_load has opened one, and running while it goes on. */
bool script_loaded(void);
bool script_running(void);

/* 0 unless a file had a line that failed. */
int script_exit_code(void);

/* Runs lines until one has to wait. Returning is itself the request for a frame, so
 * the caller runs one and calls again, which is what makes `run 600` six hundred
 * frames. script_frame comes after each frame that ran to its end. */
void script_task(void);
void script_frame(void);

/* ---- lines from a debugger ----
 *
 * They run on the machine's thread, with the machine free or held, and a session of
 * the debugger around them: a line that lets a held machine run holds it again when it
 * is done, and run, wait, call and wav hold a free one too. The stopped callback of
 * core/dap/dbg.h is told of it. When something else stops it before, as a breakpoint
 * does, the line fails, and so do those after it.
 *
 * What the program prints is known from script_open on, when whoever has the std tap of
 * core/com/manifold.h gives it to script_output too. */
void script_open(void);
bool script_is_open(void);
void script_output(int fd, const char *buf, int len);

/* Takes a line, which runs after those before it. answer is called when it is
 * finished: with ok and its value, or NULL for none, or without ok and with the
 * reason. */
typedef void (*script_answer_t)(void *user, bool ok, const char *text);
void script_line(const char *line, script_answer_t answer, void *user);

/* A line has begun and is not finished. */
bool script_busy(void);

/* The user of the debugger wants a pause, beside dbg_request_pause: a line that waits
 * for a program that is not there ends too. */
void script_pause(void);

/* The user lets the program go on: a line that runs does not hold it again. False when
 * there is none. */
bool script_continue(void);

/* The word that a command begins with, of each in turn, and NULL after the last. */
const char *script_command(size_t index);

/* ---- one expression of a debugger ----
 *
 * It changes nothing, and uses up no text: an assignment is a mistake. Call with the
 * machine held. What they give is in the pool, which the caller clears, and a failure
 * leaves its reason there. */
value_status_t script_value(value_pool_t *pool, const char *text, value_t *out);

/* What is wrong in the text of one, whatever its names are. */
value_status_t script_syntax(value_pool_t *pool, const char *text);

/* The same for an address, where a name that the machine has too is the program's. */
value_status_t script_address(value_pool_t *pool, const char *text, value_t *out);

/* to = value, for an editor that changes what it shows. It happens at once, beside a
 * line that runs, so a register can be set only while the program is stopped. */
value_status_t script_assign(value_pool_t *pool, const char *to, const char *value);

/* For expr_host_t: whether a name is one of the machine's, and its value unless out is
 * NULL. */
bool script_word(value_pool_t *pool, const char *name, size_t len, value_t *out);

/* Where clipboard is read, for a window, which keeps no clipboard of its own to
 * read. host_clipboard_get by default. */
void script_set_clipboard(const char *(*get)(void));

#ifdef __cplusplus
}
#endif

#endif /* _HOST_SOKOL_CLI_SCRIPT_H_ */
