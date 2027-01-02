/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/aud/opl.h"
#include "core/aud/psg.h"
#include "core/str/oem.h"
#include "core/sys/sys.h"
#include "core/sys/ria.h"
#include "core/api/api.h"
#include "core/api/proc.h"
#include "ria/mon/mon.h"
#include "core/str/str.h"
#include "ria/sys/phi2.h"
#include "core/ria/regs.h"
#include "core/sys/xram.h"
#include "ria/sys/mbuf.h"
#include "ria/sys/pix.h"
#include "ria/sys/resb.h"
#include "ria/sys/ria.h"
#include "ria.pio.h"
#include "machine.h"
#include <pico/stdio.h>
#include <pico/multicore.h>
#include <hardware/dma.h>
#include <hardware/structs/bus_ctrl.h>
#include <hardware/sync.h>

#define RIA_WATCHDOG_MS 250

#define RIA_ACTION_RESULT_NONE (-1)
#define RIA_ACTION_RESULT_FINISHED (-2)
#define RIA_ACTION_RESULT_TIMEOUT (-3)

static enum action_state {
    action_state_idle = 0,
    action_state_read,
    action_state_write,
    action_state_verify,
} volatile action_state = action_state_idle;
static absolute_time_t action_watchdog_timer;
static volatile int32_t action_result = RIA_ACTION_RESULT_NONE;
static int32_t saved_reset_vec = -1;
static uint16_t rw_addr;
static volatile int16_t rw_pos;
static volatile int16_t rw_end;
static ria_callback_t action_callback;

/* The interrupts belong to core 1, where act_loop alone changes the enable
 * mask, the pending sources, $FFF0 while no transfer runs, and IRQB, so the
 * 6502's read of $FFF0 clears exactly what it read and nothing puts it back.
 * Core 0 asks through irq_ask, which act_loop looks at whenever no 6502 access
 * waits. */
static volatile uint8_t irq_enabled;
static volatile uint8_t irq_pending;

/* Each source is a byte that core 0 sets to its RIA_IRQ_ bit, from the main
 * loop or an interrupt, and act_loop clears as it takes it. The command is the
 * main loop's alone, and act_loop clears it once it is done. */
enum irq_command {
    irq_command_none = 0,
    irq_command_sync, // nothing but the wait
    irq_command_take_sigint,
    irq_command_stop,
    irq_command_run,
};
static volatile union
{
    uint32_t any;
    struct
    {
        uint8_t vsync;
        uint8_t sigint;
        uint8_t op;
        uint8_t command;
    };
} irq_ask;

static void HOST_IN_RAM_FUNC irq_command(enum irq_command command)
{
    __dmb();
    irq_ask.command = command;
    while (irq_ask.command != irq_command_none)
        tight_loop_contents();
    __dmb();
}

void HOST_IN_RAM_FUNC ria_trigger_vsync(void)
{
    irq_ask.vsync = RIA_IRQ_VSYNC;
}

void HOST_IN_RAM_FUNC ria_trigger_sigint(void)
{
    irq_ask.sigint = RIA_IRQ_SIGINT;
}

/* With interrupts off, so the release follows the latch by less than the 6502
 * takes to enter its handler. */
void HOST_IN_RAM_FUNC ria_op_done(void)
{
    uint32_t irqs = save_and_disable_interrupts();
    irq_ask.op = RIA_IRQ_OP;
    __dmb();
    api_set_regs_released();
    restore_interrupts(irqs);
}

bool HOST_IN_RAM_FUNC ria_get_sigint(void)
{
    if (!irq_ask.sigint && !(irq_pending & RIA_IRQ_SIGINT))
        return false;
    irq_command(irq_command_take_sigint);
    return true;
}

void ria_run(void)
{
    irq_command(irq_command_run);
}

static int HOST_IN_FLASH_FUNC ria_verify_error_response(char *buf,
                                                                                     size_t buf_size,
                                                                                     int state,
                                                                                     unsigned)
{
    oem_snprintf(buf, buf_size, S(STR_ERR_RIA_VERIFY), state);
    return -1;
}

/* The reset vector is saved here and restored by ria_action_close. ria_task
 * calls ria_action_close between the two halves of a write, so the verify half
 * compares the bytes above $FFF9 against what the write put there. */
static void HOST_IN_FLASH_FUNC ria_action_start(void)
{
    // act_loop may still be writing $FFF0 for an interrupt that came before
    // action_state changed.
    irq_command(irq_command_sync);
    saved_reset_vec = REGSW(0xFFFC);
    REGSW(0xFFFC) = 0xFFF0;
    if (action_state == action_state_write)
    {
        // Self-modifying fast load
        // FFF0  A9 00     LDA #$00
        // FFF2  8D 00 00  STA $0000
        // FFF5  80 F9     BRA $FFF0
        REGS(0xFFF0) = 0xA9;
        REGS(0xFFF1) = buf1k[0];
        REGS(0xFFF2) = 0x8D;
        REGS(0xFFF3) = rw_addr & 0xFF;
        REGS(0xFFF4) = rw_addr >> 8;
        REGS(0xFFF5) = 0x80;
        REGS(0xFFF6) = 0xF9;
    }
    else
    {
        // Self-modifying fast load
        // FFF0  AD 00 00  LDA $0000
        // FFF3  8D FC FF  STA $FFFC/$FFFD
        // FFF6  80 F8     BRA $FFF0
        REGS(0xFFF0) = 0xAD;
        REGS(0xFFF1) = rw_addr & 0xFF;
        REGS(0xFFF2) = rw_addr >> 8;
        REGS(0xFFF3) = 0x8D;
        REGS(0xFFF4) = (action_state == action_state_verify) ? 0xFC : 0xFD;
        REGS(0xFFF5) = 0xFF;
        REGS(0xFFF6) = 0x80;
        REGS(0xFFF7) = 0xF8;
    }
    action_watchdog_timer = make_timeout_time_us(resb_get_reset_us() +
                                                 RIA_WATCHDOG_MS * 1000);
    resb_release();
}

static void ria_action_close(void)
{
    action_state = action_state_idle;
    if (saved_reset_vec >= 0)
    {
        REGSW(0xFFFC) = saved_reset_vec;
        saved_reset_vec = -1;
    }
}

/* A transfer is ended from either core. RESB goes low before the result is
 * published, so ria_task never rewrites the loop or the reset vector while
 * the 6502 can still fetch them. */
static void ria_action_end(int32_t result)
{
    resb_assert();
    __dmb();
    action_result = result;
}

static void HOST_IN_FLASH_FUNC ria_verify_start(void)
{
    action_state = action_state_verify;
    action_result = RIA_ACTION_RESULT_NONE;
    uint16_t addr = rw_addr;
    uint16_t len = mbuf_len;
    while (len && (addr + len > 0xFFFA))
        if (addr + --len <= 0xFFFF && buf1k[len] != REGS(addr + len))
            action_result = addr + len;
    while (len && (addr + len > 0xFF00))
        --len;
    if (action_result != RIA_ACTION_RESULT_NONE)
        return;
    if (!len)
    {
        action_result = RIA_ACTION_RESULT_FINISHED;
        return;
    }
    rw_end = len;
    rw_pos = 0;
    ria_action_start();
}

void HOST_IN_RAM_FUNC ria_task(void)
{
    if (action_state == action_state_idle)
        return;
    if (action_result == RIA_ACTION_RESULT_NONE)
    {
        if (time_reached(action_watchdog_timer))
            ria_action_end(RIA_ACTION_RESULT_TIMEOUT);
        return;
    }
    if (action_state == action_state_write &&
        action_result == RIA_ACTION_RESULT_FINISHED)
    {
        ria_action_close();
        ria_verify_start();
        return;
    }
    bool ok = action_result == RIA_ACTION_RESULT_FINISHED;
    if (action_result == RIA_ACTION_RESULT_TIMEOUT)
        mon_add_response_utf8(S(STR_ERR_RIA_TIMEOUT));
    else if (!ok)
        mon_add_response_fn_state(ria_verify_error_response, action_result);
    ria_action_close();
    ria_callback_t callback = action_callback;
    action_callback = NULL;
    callback(ok);
}

void HOST_IN_FLASH_FUNC ria_read_buf(uint16_t addr, ria_callback_t callback)
{
    assert(!sys_active());
    action_callback = callback;
    action_result = RIA_ACTION_RESULT_NONE;
    // avoid forbidden areas
    uint16_t len = mbuf_len;
    while (len && (addr + len > 0xFFFA))
        if (addr + --len <= 0xFFFF)
            buf1k[len] = REGS(addr + len);
        else
            buf1k[len] = 0;
    while (len && (addr + len > 0xFF00))
        buf1k[--len] = 0;
    action_state = action_state_read;
    if (!len)
    {
        action_result = RIA_ACTION_RESULT_FINISHED;
        return;
    }
    rw_addr = addr;
    rw_end = len;
    rw_pos = 0;
    ria_action_start();
}

void HOST_IN_FLASH_FUNC ria_write_buf(uint16_t addr, ria_callback_t callback)
{
    assert(!sys_active());
    action_callback = callback;
    action_result = RIA_ACTION_RESULT_NONE;
    // avoid forbidden areas
    uint16_t len = mbuf_len;
    while (len && (addr + len > 0xFFFA))
        if (addr + --len <= 0xFFFF)
            REGS(addr + len) = buf1k[len];
    while (len && (addr + len > 0xFF00))
        len--;
    rw_addr = addr;
    if (!len)
    {
        ria_verify_start();
        return;
    }
    rw_end = len;
    rw_pos = 0;
    action_state = action_state_write;
    ria_action_start();
}

// The TX register feeds a FIFO of 16 bytes, the depth of a 16550's. Its
// producer is act_loop on core 1, and its consumer is the console on core 0
// through ria_uart_tx_dequeue, which moves the bytes on into the ring that
// keeps the wire busy.
static RING(uint8_t, 16) ria_uart_tx;

bool HOST_IN_RAM_FUNC ria_uart_tx_dequeue(uint8_t *ch)
{
    return RING_GET(&ria_uart_tx, ch);
}

bool HOST_IN_RAM_FUNC ria_uart_tx_empty(void) { return !RING_LEN(&ria_uart_tx); }

static volatile int ria_uart_rx_slot = -1;

bool HOST_IN_RAM_FUNC ria_uart_rx_offer_ready(void)
{
    return ria_uart_rx_slot < 0 && !(REGS(0xFFE0) & 0b01000000);
}

void HOST_IN_RAM_FUNC ria_uart_rx_offer(uint8_t ch) { ria_uart_rx_slot = ch; }

int HOST_IN_RAM_FUNC ria_uart_rx_peek(void)
{
    int c = ria_uart_rx_slot;
    if (c >= 0)
        return c;
    if (REGS(0xFFE0) & 0b01000000)
        return REGS(0xFFE2);
    return -1;
}

bool HOST_IN_RAM_FUNC ria_uart_rx_reclaim(uint8_t *ch)
{
    int c = ria_uart_rx_slot;
    if (c >= 0)
    {
        *ch = (uint8_t)c;
        ria_uart_rx_slot = -1;
        return true;
    }
    if (REGS(0xFFE0) & 0b01000000)
    {
        *ch = REGS(0xFFE2);
        REGS(0xFFE0) &= ~0b01000000;
        REGS(0xFFE2) = 0;
        return true;
    }
    return false;
}

static void ria_uart_rx_clear(void)
{
    ria_uart_rx_slot = -1;
    REGS(0xFFE0) = 0;
    REGS(0xFFE2) = 0;
}

void ria_stop(void)
{
    irq_command(irq_command_stop);
}

/* sys_commit calls sys_stop, which lowers RESB, before it calls the break
 * hooks, so the 6502 is held in reset when ria_break closes the transfer. */
void ria_break(void)
{
    action_callback = NULL;
    ria_action_close();
    ria_uart_rx_clear();
}

ria_aud_ring_t ria_aud = {.psg_at = 0x10000, .opl_at = 0x10000};

static inline __attribute__((always_inline)) void ria_aud_push(uint16_t addr, uint32_t pix)
{
    if (addr - ria_aud.psg_at >= PSG_REGS_SIZE && addr - ria_aud.opl_at >= OPL_REGS_SIZE)
        return;
    if (!RING_PUT(&ria_aud.ring, pix))
        ria_aud.lost++;
}

/* $FFF0 and IRQB from the pending sources. The loop that the 6502 runs for a
 * transfer is at $FFF0, so they wait out the transfer, and the start of the
 * program after it clears them. */
static inline __attribute__((always_inline)) void irq_publish(uint8_t pending)
{
    irq_pending = pending;
    if (action_state != action_state_idle)
        return;
    REGS(0xFFF0) = pending;
    gpio_put(CPU_IRQB_PIN, (pending & irq_enabled) == 0);
}

/* What core 0 asked for. A source is cleared before it is latched, so one that
 * comes again after that is kept. */
static inline __attribute__((always_inline)) void irq_serve(uint32_t ask)
{
    uint8_t pending = irq_pending;
    const uint8_t command = ask >> 24;
    switch (command)
    {
    case irq_command_take_sigint:
        irq_ask.sigint = 0;
        ask &= ~((uint32_t)RIA_IRQ_SIGINT << 8);
        pending &= ~RIA_IRQ_SIGINT;
        break;
    case irq_command_run:
        irq_ask.vsync = 0;
        irq_ask.sigint = 0;
        irq_ask.op = 0;
        ask = 0;
        pending = 0;
        __attribute__((fallthrough));
    case irq_command_stop:
        irq_enabled = 0;
        break;
    }
    if (ask & RIA_IRQ_VSYNC)
        irq_ask.vsync = 0;
    if (ask & RIA_IRQ_SIGINT << 8)
        irq_ask.sigint = 0;
    if (ask & RIA_IRQ_OP << 16)
        irq_ask.op = 0;
    __dmb();
    pending |= (ask & RIA_IRQ_VSYNC) | (ask >> 8 & RIA_IRQ_SIGINT) | (ask >> 16 & RIA_IRQ_OP);
    irq_publish(pending);
    if (command)
    {
        __dmb();
        irq_ask.command = irq_command_none;
    }
}

#define CASE_READ(addr) (addr & 0x1F)
#define CASE_WRITE(addr) (0x20 | (addr & 0x1F))
#define RIA_RW0 REGS(0xFFE4)
#define RIA_STEP0 *(int8_t *)&REGS(0xFFE5)
#define RIA_ADDR0 REGSW(0xFFE6)
#define RIA_RW1 REGS(0xFFE8)
#define RIA_STEP1 *(int8_t *)&REGS(0xFFE9)
#define RIA_ADDR1 REGSW(0xFFEA)
// 6502 writes to regs can arrive later than these events.
// Make sure to use the FIFO event data in here instead.
// Everything core 1 runs is flattened into this function, which sits in
// SCRATCH_X with the registers.
__attribute__((optimize("O3"), flatten)) static void __scratch_x("act_loop") act_loop(void)
{
    bool vectored = false;
    while (true)
    {
        RIA_RW0 = xram[RIA_ADDR0];
        RIA_RW1 = xram[RIA_ADDR1];
        if (!(RIA_ACT_PIO->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + RIA_ACT_SM))))
        {
            uint32_t rw_addr_data = RIA_ACT_PIO->rxf[RIA_ACT_SM];
            // Until the reset vector is fetched, reads are the reset
            // sequence repeating the address the 6502 stopped on.
            if (!((1u << CPU_RESB_PIN) & sio_hw->gpio_in))
                vectored = false;
            else if (!vectored)
                vectored = (rw_addr_data >> 8) == CASE_READ(0xFFFC);
            else
            {
                uint32_t data = rw_addr_data & 0xFF;
                switch (rw_addr_data >> 8)
                {
                case CASE_READ(0xFFF4): // action write
                    if (action_state == action_state_write)
                    {
                        if (rw_pos == rw_end)
                            ria_action_end(RIA_ACTION_RESULT_FINISHED);
                        else if (++rw_pos < rw_end)
                        {
                            REGS(0xFFF1) = buf1k[rw_pos];
                            REGSW(0xFFF3) += 1;
                        }
                        else // LDA, so RESB never drops in a write cycle
                            REGS(0xFFF2) = 0xAD;
                    }
                    break;
                case CASE_WRITE(0xFFFD): // action read
                    if (action_state == action_state_read)
                    {
                        REGSW(0xFFF1) += 1;
                        buf1k[rw_pos] = data;
                        if (++rw_pos == rw_end)
                            ria_action_end(RIA_ACTION_RESULT_FINISHED);
                    }
                    break;
                case CASE_WRITE(0xFFFC): // action verify
                    if (action_state == action_state_verify)
                    {
                        REGSW(0xFFF1) += 1;
                        if (buf1k[rw_pos] != data)
                            ria_action_end(REGSW(0xFFF1) - 1);
                        else if (++rw_pos == rw_end)
                            ria_action_end(RIA_ACTION_RESULT_FINISHED);
                    }
                    break;
                case CASE_WRITE(0xFFF0): // IRQ enable mask
                    irq_enabled = data;
                    __attribute__((fallthrough));
                case CASE_READ(0xFFF0): // IRQ event read + selective clear
                    if (action_state == action_state_idle)
                        irq_publish(irq_pending & ~data);
                    break;
                case CASE_WRITE(0xFFEF): // OS function call
                    API_OP = data;       // get ahead of DMA
                    api_set_regs_blocked();
                    if (data == 0x00) // ria_drop()
                    {
                        API_STACK = 0;
                        xstack_ptr = XSTACK_SIZE;
                        api_return_ax(0);
                        api_set_regs_released();
                    }
                    else if (data == 0xFF) // exit()
                    {
                        proc_exit((int16_t)API_AX);
                    }
                    break;
                case CASE_WRITE(0xFFEC): // xstack
                    if (xstack_ptr)
                        xstack[--xstack_ptr] = data;
                    API_STACK = xstack[xstack_ptr];
                    break;
                case CASE_READ(0xFFEC): // xstack
                    if (xstack_ptr < XSTACK_SIZE)
                        ++xstack_ptr;
                    API_STACK = xstack[xstack_ptr];
                    break;
                case CASE_WRITE(0xFFE8): // W XRAM1
                {
                    /* RW1 is current before the write is queued, so the
                     * queue costs the next event and not the 6502's next
                     * read of RW1. */
                    uint16_t addr = RIA_ADDR1;
                    xram[addr] = data;
                    const uint32_t pix = PIX_MESSAGE(PIX_DEVICE_XRAM, 0, data, addr);
                    PIX_PIO->txf[PIX_SM] = pix;
                    RIA_ADDR1 = addr + RIA_STEP1;
                    RIA_RW1 = xram[RIA_ADDR1];
                    ria_aud_push(addr, pix);
                    break;
                }
                case CASE_READ(0xFFE8): // R XRAM1
                    RIA_ADDR1 += RIA_STEP1;
                    break;
                case CASE_WRITE(0xFFE4): // W XRAM0
                {
                    uint16_t addr = RIA_ADDR0;
                    xram[addr] = data;
                    const uint32_t pix = PIX_MESSAGE(PIX_DEVICE_XRAM, 0, data, addr);
                    PIX_PIO->txf[PIX_SM] = pix;
                    RIA_ADDR0 = addr + RIA_STEP0;
                    RIA_RW0 = xram[RIA_ADDR0];
                    ria_aud_push(addr, pix);
                    break;
                }
                case CASE_READ(0xFFE4): // R XRAM0
                    RIA_ADDR0 += RIA_STEP0;
                    break;
                case CASE_READ(0xFFE2): // UART Rx
                {
                    int ch = ria_uart_rx_slot;
                    if (ch >= 0)
                    {
                        REGS(0xFFE2) = (uint8_t)ch;
                        REGS(0xFFE0) |= 0b01000000;
                        ria_uart_rx_slot = -1;
                    }
                    else
                    {
                        REGS(0xFFE0) &= ~0b01000000;
                        REGS(0xFFE2) = 0;
                    }
                    break;
                }
                case CASE_WRITE(0xFFE1): // UART Tx
                    RING_PUT(&ria_uart_tx, (uint8_t)data);
                    if (RING_AVAIL(&ria_uart_tx))
                        REGS(0xFFE0) |= 0b10000000;
                    else
                        REGS(0xFFE0) &= ~0b10000000;
                    break;
                case CASE_READ(0xFFE0): // UART Tx/Rx flow control
                {
                    uint8_t flags = REGS(0xFFE0);
                    if (!(flags & 0b01000000))
                    {
                        int ch = ria_uart_rx_slot;
                        if (ch >= 0)
                        {
                            REGS(0xFFE2) = (uint8_t)ch;
                            flags |= 0b01000000;
                            ria_uart_rx_slot = -1;
                        }
                    }
                    if (RING_AVAIL(&ria_uart_tx))
                        flags |= 0b10000000;
                    else
                        flags &= ~0b10000000;
                    REGS(0xFFE0) = flags;
                    break;
                }
                }
            }
        }
        else
        {
            const uint32_t ask = irq_ask.any;
            if (ask)
                irq_serve(ask);
        }
    }
}

static void HOST_IN_FLASH_FUNC ria_cs_rwb_pio_init(void)
{
    uint offset = pio_add_program(RIA_CS_RWB_PIO, &ria_cs_rwb_program);
    pio_sm_config config = ria_cs_rwb_program_get_default_config(offset);
    sm_config_set_in_pins(&config, RIA_PIN_BASE);
    sm_config_set_in_shift(&config, false, false, 0);
    sm_config_set_in_pin_count(&config, 2);
    sm_config_set_out_pins(&config, RIA_DATA_PIN_BASE, 8);
    sm_config_set_out_shift(&config, true, false, 0);
    sm_config_set_out_pin_count(&config, 8);
    sm_config_set_jmp_pin(&config, CPU_PHI2_PIN);
    pio_sm_init(RIA_CS_RWB_PIO, RIA_CS_RWB_SM, offset, &config);
    pio_sm_set_enabled(RIA_CS_RWB_PIO, RIA_CS_RWB_SM, true);
}

static void HOST_IN_FLASH_FUNC ria_write_pio_init(void)
{
    // PIO to manage PHI2 clock and 6502 writes
    uint offset = pio_add_program(RIA_WRITE_PIO, &ria_write_program);
    pio_sm_config config = ria_write_program_get_default_config(offset);
    sm_config_set_in_pins(&config, RIA_PIN_BASE);
    sm_config_set_in_shift(&config, false, false, 0);
    sm_config_set_out_pins(&config, RIA_DATA_PIN_BASE, 8);
    sm_config_set_sideset_pins(&config, CPU_PHI2_PIN);
    pio_gpio_init(RIA_WRITE_PIO, CPU_PHI2_PIN);
    pio_sm_set_consecutive_pindirs(RIA_WRITE_PIO, RIA_WRITE_SM, CPU_PHI2_PIN, 1, true);
    pio_sm_init(RIA_WRITE_PIO, RIA_WRITE_SM, offset, &config);
    pio_sm_put(RIA_WRITE_PIO, RIA_WRITE_SM, (uintptr_t)regs >> 5);
    pio_sm_exec_wait_blocking(RIA_WRITE_PIO, RIA_WRITE_SM, pio_encode_pull(false, true));
    pio_sm_exec_wait_blocking(RIA_WRITE_PIO, RIA_WRITE_SM, pio_encode_mov(pio_y, pio_osr));
    pio_sm_set_enabled(RIA_WRITE_PIO, RIA_WRITE_SM, true);

    // Need both channels now to configure chain ping-pong
    int addr_chan = dma_claim_unused_channel(true);
    int data_chan = dma_claim_unused_channel(true);

    dma_channel_config data_dma = dma_channel_get_default_config(data_chan);
    channel_config_set_high_priority(&data_dma, true);
    channel_config_set_dreq(&data_dma, pio_get_dreq(RIA_WRITE_PIO, RIA_WRITE_SM, false));
    channel_config_set_read_increment(&data_dma, false);
    channel_config_set_transfer_data_size(&data_dma, DMA_SIZE_8);
    channel_config_set_chain_to(&data_dma, addr_chan);
    dma_channel_configure(
        data_chan,
        &data_dma,
        regs,                              // dst
        &RIA_WRITE_PIO->rxf[RIA_WRITE_SM], // src
        1,
        false);

    // DMA move address from PIO into the data DMA config
    dma_channel_config addr_dma = dma_channel_get_default_config(addr_chan);
    channel_config_set_high_priority(&addr_dma, true);
    channel_config_set_dreq(&addr_dma, pio_get_dreq(RIA_WRITE_PIO, RIA_WRITE_SM, false));
    channel_config_set_read_increment(&addr_dma, false);
    channel_config_set_chain_to(&addr_dma, data_chan);
    dma_channel_configure(
        addr_chan,
        &addr_dma,
        &dma_channel_hw_addr(data_chan)->write_addr, // dst
        &RIA_WRITE_PIO->rxf[RIA_WRITE_SM],           // src
        1,
        true);
}

static void HOST_IN_FLASH_FUNC ria_read_pio_init(void)
{
    // PIO for 6502 reads
    uint offset = pio_add_program(RIA_READ_PIO, &ria_read_program);
    pio_sm_config config = ria_read_program_get_default_config(offset);
    sm_config_set_in_pins(&config, RIA_ADDR_PIN_BASE);
    sm_config_set_in_shift(&config, false, true, 5);
    sm_config_set_out_pins(&config, RIA_DATA_PIN_BASE, 8);
    sm_config_set_out_shift(&config, true, true, 8);
    for (int i = RIA_DATA_PIN_BASE; i < RIA_DATA_PIN_BASE + 8; i++)
        pio_gpio_init(RIA_READ_PIO, i);
    pio_sm_init(RIA_READ_PIO, RIA_READ_SM, offset, &config);
    pio_sm_put(RIA_READ_PIO, RIA_READ_SM, (uintptr_t)regs >> 5);
    pio_sm_exec_wait_blocking(RIA_READ_PIO, RIA_READ_SM, pio_encode_pull(false, true));
    pio_sm_exec_wait_blocking(RIA_READ_PIO, RIA_READ_SM, pio_encode_mov(pio_y, pio_osr));
    pio_sm_set_enabled(RIA_READ_PIO, RIA_READ_SM, true);

    // Need both channels now to configure chain ping-pong
    int addr_chan = dma_claim_unused_channel(true);
    int data_chan = dma_claim_unused_channel(true);

    // DMA move the requested memory data to PIO for output
    dma_channel_config data_dma = dma_channel_get_default_config(data_chan);
    channel_config_set_high_priority(&data_dma, true);
    channel_config_set_dreq(&data_dma, pio_get_dreq(RIA_READ_PIO, RIA_READ_SM, true));
    channel_config_set_transfer_data_size(&data_dma, DMA_SIZE_8);
    channel_config_set_chain_to(&data_dma, addr_chan);
    dma_channel_configure(
        data_chan,
        &data_dma,
        &RIA_READ_PIO->txf[RIA_READ_SM], // dst
        regs,                            // src
        1,
        false);

    // DMA move address from PIO into the data DMA config
    dma_channel_config addr_dma = dma_channel_get_default_config(addr_chan);
    channel_config_set_high_priority(&addr_dma, true);
    channel_config_set_dreq(&addr_dma, pio_get_dreq(RIA_READ_PIO, RIA_READ_SM, false));
    channel_config_set_read_increment(&addr_dma, false);
    channel_config_set_chain_to(&addr_dma, data_chan);
    dma_channel_configure(
        addr_chan,
        &addr_dma,
        &dma_channel_hw_addr(data_chan)->read_addr, // dst
        &RIA_READ_PIO->rxf[RIA_READ_SM],            // src
        1,
        true);
}

static void HOST_IN_FLASH_FUNC ria_act_pio_init(void)
{
    // PIO to supply action loop with events
    uint offset = pio_add_program(RIA_ACT_PIO, &ria_action_program);
    pio_sm_config config = ria_action_program_get_default_config(offset);
    sm_config_set_in_pins(&config, RIA_PIN_BASE);
    sm_config_set_in_shift(&config, true, true, 32);
    pio_sm_init(RIA_ACT_PIO, RIA_ACT_SM, offset, &config);
    // The action program reports a read only at an offset that is a multiple
    // of four or that equals the last value written to its TX FIFO, so the
    // $FFE2 offset is written there.
    pio_sm_put(RIA_ACT_PIO, RIA_ACT_SM, 0xFFE2 & 0x1F); // UART Rx
    pio_sm_set_enabled(RIA_ACT_PIO, RIA_ACT_SM, true);
    multicore_launch_core1(act_loop);
}

void HOST_IN_FLASH_FUNC ria_init(void)
{
    // drive irq pin
    gpio_init(CPU_IRQB_PIN);
    gpio_put(CPU_IRQB_PIN, true);
    gpio_set_dir(CPU_IRQB_PIN, true);

    // safety check for compiler alignment
    assert(!((uintptr_t)regs & 0x1F));

    // Adjustments for GPIO performance. Important!
    for (int i = RIA_PIN_BASE; i < RIA_PIN_BASE + 15; i++)
    {
        pio_gpio_init(pio0, i); // any pio
        gpio_set_pulls(i, false, false);
        gpio_set_input_hysteresis_enabled(i, false);
        hw_set_bits(&pio0->input_sync_bypass, 1u << i);
        hw_set_bits(&pio1->input_sync_bypass, 1u << i);
        hw_set_bits(&pio2->input_sync_bypass, 1u << i);
    }

    /* A 6502 read is served by two chained DMA transfers that must finish
     * within one PHI2 cycle. In RAM these bits put the DMA and core 0 ahead
     * of core 1, which runs from SCRATCH_X. Erratum RP2350-E27 rewires them
     * at the PIO, USB and DMA registers, where they put the DMA and core 1
     * ahead of core 0. */
    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_PROC0_BITS |
                            BUSCTRL_BUS_PRIORITY_DMA_R_BITS |
                            BUSCTRL_BUS_PRIORITY_DMA_W_BITS;

    // the inits
    ria_cs_rwb_pio_init();
    ria_write_pio_init();
    ria_read_pio_init();
    ria_act_pio_init();
}

void ria_reclock(uint16_t clkdiv_int, uint8_t clkdiv_frac)
{
    // chip_select doesn't reclock
    pio_sm_set_clkdiv_int_frac(RIA_WRITE_PIO, RIA_WRITE_SM, clkdiv_int, clkdiv_frac);
    pio_sm_set_clkdiv_int_frac(RIA_READ_PIO, RIA_READ_SM, clkdiv_int, clkdiv_frac);
    pio_sm_set_clkdiv_int_frac(RIA_ACT_PIO, RIA_ACT_SM, clkdiv_int, clkdiv_frac);
}
