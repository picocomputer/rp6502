/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "mmio_test.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define MMIO_TEST_REGS 256
#define MMIO_TEST_WINDOWS 8

typedef struct
{
    uint32_t addr;
    uint32_t word;
    /* What a command register handed out, and what it held then. */
    uint32_t cell, shown;
    mmio_test_read_fn read;
    mmio_test_write_fn write;
} mmio_test_reg_t;

typedef struct
{
    uint32_t addr;
    uint8_t *bytes;
    size_t size;
} mmio_test_window_t;

static mmio_test_reg_t regs[MMIO_TEST_REGS];
static size_t nregs;
static mmio_test_window_t windows[MMIO_TEST_WINDOWS];
static size_t nwindows;
/* The command register the firmware last reached, until it is told. */
static mmio_test_reg_t *pending;
static uint32_t last;

void mmio_test_reset(void)
{
    memset(regs, 0, sizeof regs);
    nregs = 0;
    nwindows = 0;
    pending = NULL;
}

static mmio_test_reg_t *reg(uint32_t addr)
{
    for (size_t i = 0; i < nregs; i++)
        if (regs[i].addr == addr)
            return &regs[i];
    assert(nregs < MMIO_TEST_REGS);
    regs[nregs].addr = addr;
    return &regs[nregs++];
}

void mmio_test_set(uint32_t addr, uint32_t word)
{
    mmio_test_settle();
    reg(addr)->word = word;
}

uint32_t mmio_test_get(uint32_t addr)
{
    mmio_test_settle();
    return reg(addr)->word;
}

void mmio_test_reg(uint32_t addr, mmio_test_read_fn read, mmio_test_write_fn write)
{
    mmio_test_settle();
    mmio_test_reg_t *r = reg(addr);
    r->read = read;
    r->write = write;
}

void mmio_test_window(uint32_t addr, void *bytes, size_t size)
{
    assert(nwindows < MMIO_TEST_WINDOWS);
    windows[nwindows].addr = addr;
    windows[nwindows].bytes = bytes;
    windows[nwindows].size = size;
    nwindows++;
}

void mmio_test_settle(void)
{
    mmio_test_reg_t *r = pending;
    pending = NULL;
    if (r && r->cell != r->shown)
        r->write(r->addr, r->cell);
}

uint32_t mmio_test_last(void)
{
    return last;
}

volatile void *mmio_at(uint32_t addr)
{
    mmio_test_settle();
    last = addr;
    for (size_t i = 0; i < nwindows; i++)
        if (addr - windows[i].addr < windows[i].size)
            return windows[i].bytes + (addr - windows[i].addr);
    mmio_test_reg_t *r = reg(addr);
    if (r->read)
        r->word = r->read(addr);
    if (!r->write)
        return &r->word;
    r->cell = r->shown = r->word | MMIO_TEST_UNWRITTEN;
    pending = r;
    return &r->cell;
}
