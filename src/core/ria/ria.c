/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "core/api/proc.h"
#include "core/com/com.h"
#include "core/com/manifold.h"
#include "core/com/rln.h"
#include "core/dap/dbg.h"
#include "core/wdc/cpu.h"
#include "core/ria/regs.h"
#include "core/sys/xram.h"
#include "core/sys/driver.h"
#include "core/api/api.h"
#include "core/aud/mix.h"
#include "core/ria/ria.h"
#include "core/sys/hot.h"

static ria_t ria;

#define RIA_SST(X)                                              \
    X(U64, ria.PINS)                                            \
    X(U8, ria.irq_enabled)                                      \
    X(U8, ria.irq_pending)
SST_TABLE(ria, RIA_SST)

/* Every read is answered from regs[], as the Pico's register file answers it,
 * so regs[0x10] is kept in step with the flags the RIA holds. */
static void ria_irq_publish(void)
{
    regs[0x10] = ria.irq_pending;
}

/* RW0 and RW1 show the XRAM byte at their address, the way the Pico's action
 * loop keeps them. */
static void ria_rw_publish(void)
{
    regs[0x04] = xram[REGSW(0xFFE6)];
    regs[0x08] = xram[REGSW(0xFFEA)];
}

void ria_trigger_sigint(void)
{
    ria.irq_pending |= RIA_IRQ_SIGINT;
    ria_irq_publish();
}

void ria_trigger_vsync(void)
{
    ria.irq_pending |= RIA_IRQ_VSYNC;
    ria_irq_publish();
}

void ria_op_done(void)
{
    ria.irq_pending |= RIA_IRQ_OP;
    ria_irq_publish();
    api_set_regs_released();
}

bool ria_irq_asserted(void)
{
    return (ria.irq_pending & ria.irq_enabled) != 0;
}

/* api_task refuses to latch op 0x00 and op 0xFF, so those two are serviced here,
 * inside the write that requested them, and latch no interrupt. Every other op is latched and dispatched
 * by api_task, called once here so a quick one finishes without waiting for the
 * machine's next task pass. */
static void ria_syscall(uint8_t op)
{
    api_set_regs_blocked();
    switch (op)
    {
    case 0x00: /* DROP_XSTACK */
        xstack_ptr = XSTACK_SIZE;
        (void)api_return_ax(0);
        api_set_regs_released();
        return;
    case 0xFF: /* EXIT */
    {
        /* Read first, because api_return_ax overwrites A and X with its own
         * return value. */
        int16_t code = (int16_t)API_AX;
        (void)api_return_ax(0);
        api_set_regs_released();
        proc_exit(code);
        return;
    }
    default:
        api_task();
        return;
    }
}

static uint8_t rw_read(int which)
{
    uint16_t addr = which ? REGSW(0xFFEA) : REGSW(0xFFE6);
    int8_t step = (int8_t)(which ? regs[0x09] : regs[0x05]);
    uint8_t v = which ? regs[0x08] : regs[0x04];
    addr = (uint16_t)(addr + step);
    if (which)
        REGSW(0xFFEA) = addr;
    else
        REGSW(0xFFE6) = addr;
    return v;
}

void ria_xram_write(uint16_t addr, uint8_t data)
{
    aud_xram_write(addr, data);
    xram[addr] = data;
}

static void rw_write(int which, uint8_t data)
{
    uint16_t addr = which ? REGSW(0xFFEA) : REGSW(0xFFE6);
    int8_t step = (int8_t)(which ? regs[0x09] : regs[0x05]);
    ria_xram_write(addr, data);
    addr = (uint16_t)(addr + step);
    if (which)
        REGSW(0xFFEA) = addr;
    else
        REGSW(0xFFE6) = addr;
}

void ria_uart_rx_offer(uint8_t ch)
{
    regs[0x02] = ch;
    regs[0x00] |= RIA_UART_RX_READY;
}

bool ria_uart_rx_reclaim(uint8_t *ch)
{
    if (!(regs[0x00] & RIA_UART_RX_READY))
        return false;
    *ch = regs[0x02];
    regs[0x00] &= ~RIA_UART_RX_READY;
    regs[0x02] = 0;
    return true;
}

int ria_uart_rx_peek(void)
{
    if (!(regs[0x00] & RIA_UART_RX_READY))
        return -1;
    return regs[0x02];
}

void ria_break(void)
{
    regs[0x00] &= ~RIA_UART_RX_READY;
    regs[0x02] = 0;
}

/* The TX register feeds a FIFO of 16 bytes, as the Pico's does, and its
 * bytes wait in the console's output: TX is ready while fewer than 16 wait
 * there to go out at the line's pace, and a byte written to a full FIFO is
 * lost. The line editor's reply to a key goes out whole, so the program
 * waits while one does. */
#define RIA_TX_FIFO 16
static bool ria_tx_ready(void)
{
    return manifold_tx_len() < RIA_TX_FIFO && manifold_cts() && !rln_replying();
}

/* In the loop of the 6502 a call would cost 3 % of all its speed. */
HOT_INLINE uint8_t ria_read(uint16_t addr)
{
    switch (addr & 0x1F)
    {
    case 0x00: /* READY */
    {
        if (!(regs[0x00] & RIA_UART_RX_READY))
            com_rx_stage();
        if (ria_tx_ready())
            regs[0x00] |= RIA_UART_TX_READY;
        else
            regs[0x00] &= ~RIA_UART_TX_READY;
        return regs[0x00];
    }
    case 0x02: /* RX */
    {
        uint8_t v = regs[0x02];
        /* The refill reads the console through com_rx_stage, which takes the
         * staged byte back before it reads any source. Drop the staged byte
         * first, or the refill hands back the one being returned here. */
        regs[0x02] = 0;
        regs[0x00] &= ~RIA_UART_RX_READY;
        com_rx_stage();
        return v;
    }
    case 0x04: /* RW0 */
        return rw_read(0);
    case 0x08: /* RW1 */
        return rw_read(1);
    case 0x0C: /* XSTACK pop */
    {
        uint8_t v = regs[0x0C];
        if (xstack_ptr < XSTACK_SIZE)
            xstack_ptr++;
        regs[0x0C] = xstack[xstack_ptr];
        return v;
    }
    case 0x10: /* IRQ */
    {
        uint8_t live = regs[0x10];
        ria.irq_pending = 0;
        ria_irq_publish();
        return live;
    }
    default:
        return regs[addr & 0x1F];
    }
}

/* IRQB is sampled before the register access, because a read of $FFF0
 * acknowledges the pending flags and the line must still show asserted for the
 * cycle that read it. */
bool ria_tick(uint16_t addr, bool read, uint8_t *data)
{
    const bool selected = addr >= RIA_MMAP_LO && addr <= RIA_MMAP_HI;
    const bool irq = ria_irq_asserted();

    ria_rw_publish();
    if (selected)
    {
        /* A read or a write of RW0 or RW1 is one of the byte of XRAM at its
         * address, which the breakpoints there are told of. */
        const int reg = addr & 0x1F;
        const bool told = dbg_watch_armed && (reg == 0x04 || reg == 0x08) && dbg_is_active();
        const uint16_t at = reg == 0x04 ? REGSW(0xFFE6) : REGSW(0xFFEA);
        if (read)
            *data = ria_read(addr);
        else
            ria_reg_write(addr, *data);
        ria_rw_publish();
        if (told)
            dbg_xram_access(at, !read);
    }

    ria.PINS = (addr & 0x1F) * RIA_PIN_A0 | (uint64_t)*data * RIA_PIN_D0;
    if (read)
        ria.PINS |= RIA_PIN_RW;
    if (irq)
        ria.PINS |= RIA_PIN_IRQ;
    if (selected)
        ria.PINS |= RIA_PIN_CS;

    return irq;
}

void *ria_chip(void) { return &ria; }

void ria_reg_write(uint16_t addr, uint8_t data)
{
    switch (addr & 0x1F)
    {
    case 0x01: /* TX */
        if (ria_tx_ready())
            manifold_putchar_raw((char)data);
        if (!ria_tx_ready())
            regs[0x00] &= ~RIA_UART_TX_READY;
        return;
    case 0x04: /* RW0 */
        rw_write(0, data);
        return;
    case 0x08: /* RW1 */
        rw_write(1, data);
        return;
    case 0x0C: /* XSTACK push */
        if (xstack_ptr > 0)
            xstack[--xstack_ptr] = data;
        regs[0x0C] = xstack[xstack_ptr];
        return;
    case 0x0F: /* OP */
        regs[0x0F] = data;
        ria_syscall(data);
        return;
    case 0x10: /* IRQ */
        ria.irq_enabled = data;
        /* The write acknowledges every source it enables, so a source left
         * disabled keeps its pending bit. */
        ria.irq_pending &= ~data;
        ria_irq_publish();
        return;
    default:
        regs[addr & 0x1F] = data;
        return;
    }
}

/* The SIGINT attribute (core/api/attr.c) reads the same latch the $FFF0
 * interrupt does, so a program can poll for Ctrl-C without enabling the
 * interrupt at all. */
bool ria_get_sigint(void)
{
    if (!(ria.irq_pending & RIA_IRQ_SIGINT))
        return false;
    ria.irq_pending &= ~RIA_IRQ_SIGINT;
    ria_irq_publish();
    return true;
}

void ria_run(void)
{
    ria.irq_enabled = 0;
    ria.irq_pending = 0;
    regs[0x10] = 0;
}

uint8_t ria_reg_read(uint16_t addr) { return ria_read(addr); }

uint8_t ria_bus_read(uint16_t addr)
{
    ria_rw_publish();
    const uint8_t data = ria_read(addr);
    ria_rw_publish();
    return data;
}

void ria_bus_write(uint16_t addr, uint8_t data)
{
    ria_reg_write(addr, data);
    ria_rw_publish();
}
