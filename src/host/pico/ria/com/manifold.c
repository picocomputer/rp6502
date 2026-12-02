/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/api/proc.h"
#include "core/com/com.h"
#include "core/com/dcon.h"
#include "core/com/manifold_tx.h"
#include "core/sys/ria.h"
#include "ria/sys/pix.h"
#include "ria/sys/ria.h"
#include "ria/sys/vga.h"
#include "core/sys/ring.h"
#include "core/term/vterm.h"
#include "ria/com/manifold.h"
#include "core/com/rln.h"
#include "ria/com/com_telnet.h"
#include "machine.h"
#include <pico/stdlib.h>
#include <pico/stdio/driver.h>
#include <stdio.h>

void manifold_putchar_raw(char c)
{
    manifold_tx_try_put(COM_TERM_ALL, c);
}

/* stderr goes out as stdout does. */
size_t manifold_write(int fd, const char *buf, size_t n)
{
    (void)fd;
    size_t i = 0;
    for (; i < n && manifold_cts(); i++)
        manifold_putchar(buf[i]);
    return i;
}

static RING(uint8_t, 32) manifold_uart_tx;
static RING(uint8_t, MANIFOLD_RING_SIZE) manifold_uart_rx;

/* The console's terminal is fed every byte the VGA's terminal gets, as it is
 * sent. */
static int (*manifold_term_out)(const char *buf, int len, bool force);

void manifold_set_term_out(int (*out_chars)(const char *buf, int len, bool force))
{
    manifold_term_out = out_chars;
}

/* One byte on its way to the VGA's terminal, or to the wire with no VGA, to
 * the console's terminal too. */
static void HOST_IN_RAM_FUNC manifold_term_feed(char ch)
{
    if (manifold_term_out)
        manifold_term_out(&ch, 1, true);
}

static void HOST_IN_RAM_FUNC manifold_uart_drain_wire(void)
{
    while (uart_is_readable(MANIFOLD_UART))
    {
        uint8_t c = (uint8_t)uart_get_hw(MANIFOLD_UART)->dr;
        if (c == 0x03)
            ria_trigger_sigint();
        RING_PUT(&manifold_uart_rx, c);
    }
}

void HOST_IN_RAM_FUNC manifold_uart_drain_rx(void)
{
    manifold_uart_drain_wire();
    /* The debug console types on the UART's wire. Unlike the wire, it holds
     * what the ring has no room for. */
    char ch;
    while (RING_AVAIL(&manifold_uart_rx) && dcon_read(&ch, 1))
    {
        if (ch == 0x03)
            ria_trigger_sigint();
        RING_PUT(&manifold_uart_rx, (uint8_t)ch);
    }
}

/* manifold_task drains the UART's hardware FIFO into the ring once per pass. */
size_t HOST_IN_RAM_FUNC manifold_uart_read(char *buf, size_t length)
{
    return RING_OUT(&manifold_uart_rx, buf, (uint32_t)length);
}

int HOST_IN_RAM_FUNC manifold_uart_peek(size_t offset)
{
    return offset < RING_LEN(&manifold_uart_rx) ? *RING_AT(&manifold_uart_rx, offset) : -1;
}

/* What the wire brought goes. What the debug console's tool typed and the
 * ring has not taken stays in the tool's ring, as on every host, so input
 * typed before a reboot the tool asks for reaches the console after it. */
void HOST_IN_FLASH_FUNC manifold_uart_clear(void)
{
    manifold_uart_drain_wire();
    RING_SKIP(&manifold_uart_rx, RING_LEN(&manifold_uart_rx));
}

static bool HOST_IN_RAM_FUNC manifold_uart_tx_writable(void)
{
    return RING_AVAIL(&manifold_uart_tx) != 0;
}

static void manifold_uart_tx_write(char ch)
{
    RING_PUT(&manifold_uart_tx, (uint8_t)ch);
}

/* With the VGA connected, the UART's TX pin carries the backchannel, so a
 * byte written to the UART reaches no wire. Each byte sent to the VGA over
 * PIX still goes through the UART, which spaces them one character time
 * apart, so the VGA's small PIX FIFO is never overrun. None goes while the
 * VGA's gate is shut, a code page is still to go, or the byte before it has
 * not had its time at the console's speed (vga_console_ready). */
static bool HOST_IN_RAM_FUNC manifold_vga_writable(void)
{
    return (uart_get_hw(MANIFOLD_UART)->fr & UART_UARTFR_TXFE_BITS) && vga_console_ready();
}

static void HOST_IN_RAM_FUNC manifold_vga_write(uint8_t reg, char ch)
{
    uart_putc_raw(MANIFOLD_UART, ch);
    pix_send_blocking(PIX_DEVICE_VGA, 0xF, reg, (uint8_t)ch);
}

static void HOST_IN_RAM_FUNC manifold_uart_drain_tx(void)
{
    bool vga = vga_connected();
    while (RING_LEN(&manifold_uart_tx))
    {
        /* A paced debug console holds the wire, and everything behind it,
         * until its tool has read. */
        if (!dcon_room() ||
            (vga ? !manifold_vga_writable()
                 : (uart_get_hw(MANIFOLD_UART)->fr & UART_UARTFR_TXFF_BITS)))
            break;
        char ch = (char)*RING_AT(&manifold_uart_tx, 0);
        /* A byte that would scroll a region the VGA is still moving waits,
         * and everything behind it. */
        if (vga && manifold_term_out && term_holds(&vterm, (uint8_t)ch))
            break;
        RING_SKIP(&manifold_uart_tx, 1);
        if (vga)
            manifold_vga_write(0x03, ch);
        else
            uart_putc_raw(MANIFOLD_UART, ch);
        /* The debug console hears the UART's wire, at the wire's pace. */
        dcon_write(&ch, 1);
        manifold_term_feed(ch);
    }
}

static void manifold_uart_flush(void)
{
    while (RING_LEN(&manifold_uart_tx))
        manifold_uart_drain_tx();
    while (uart_get_hw(MANIFOLD_UART)->fr & UART_UARTFR_BUSY_BITS)
        tight_loop_contents();
}

/* Bytes go out in runs: a ring keeps the wire until it is empty, so the RIA's
 * own output and the 6502's TX register never interleave inside an escape
 * sequence. The 6502's run gives way when core 0's ring is full, because a
 * printf waits on that ring, while the 6502 waits on READY without harm. */
static bool manifold_tx_from_ria;

static bool HOST_IN_RAM_FUNC manifold_tx_waiting(void)
{
    /* The line editor's reply to a key goes out whole, and the 6502's
     * output waits behind it. */
    return manifold_tx_from_ria ? !ria_uart_tx_empty() && !rln_replying()
                                : manifold_tx_len() != 0;
}

/* A byte for the screen's terminal alone goes over PIX as TERM_TX, never on
 * the UART wire. It waits for the UART's ring to empty, because the bytes in
 * that ring reach the screen over PIX as UART_TX as they leave it. With no
 * VGA only the console's terminal gets it. */
static bool HOST_IN_RAM_FUNC manifold_screen_writable(void)
{
    return !vga_connected() || (!RING_LEN(&manifold_uart_tx) && manifold_vga_writable());
}

/* The same wait for a byte to the screen alone, which is never the 6502's. */
static bool HOST_IN_RAM_FUNC manifold_screen_holds(uint8_t ch)
{
    return vga_connected() && manifold_term_out && term_holds(&vterm, ch);
}

static void HOST_IN_RAM_FUNC manifold_screen_write(char ch)
{
    if (vga_connected())
        manifold_vga_write(0x05, ch);
    manifold_term_feed(ch);
}

/* Each entry goes, in order, to the terminals it is for, and waits only for
 * room in their rings. The 6502's output is for every terminal. term.c hears
 * the UART, so a byte for both goes to the UART alone. */
static void HOST_IN_RAM_FUNC manifold_tx_fanout(void)
{
    while (true)
    {
        if (manifold_tx_from_ria && manifold_tx_len() == MANIFOLD_TX_SIZE)
            manifold_tx_from_ria = false;
        if (!manifold_tx_waiting())
        {
            manifold_tx_from_ria = !manifold_tx_from_ria;
            if (!manifold_tx_waiting())
                break;
        }
        uint8_t to = manifold_tx_from_ria ? COM_TERM_ALL : manifold_tx_at(0).to;
        if ((to & COM_TERM_UART) ? !manifold_uart_tx_writable()
                                 : (to & COM_TERM_SCREEN) &&
                                       (!manifold_screen_writable() ||
                                        manifold_screen_holds(manifold_tx_at(0).ch)))
            break;
        if ((to & COM_TERM_TEL) && !com_telnet_tx_writable())
            break;
        uint8_t ch;
        if (manifold_tx_from_ria)
            ria_uart_tx_dequeue(&ch);
        else
        {
            ch = manifold_tx_at(0).ch;
            manifold_tx_skip(1);
        }
        if (to & COM_TERM_UART)
            manifold_uart_tx_write((char)ch);
        else if (to & COM_TERM_SCREEN)
            manifold_screen_write((char)ch);
        if (to & COM_TERM_TEL)
            com_telnet_tx_write((char)ch);
    }
}

static void manifold_stdio_pump(void)
{
    manifold_tx_fanout();
    manifold_uart_drain_tx();
    manifold_uart_drain_rx();
    com_telnet_pump();
}

/* A byte must go into core 0's output and none is left: the console is
 * pumped until the terminals take some. */
void manifold_tx_make_room(void)
{
    manifold_stdio_pump();
}

/* manifold_task sends core 0's output. */
void manifold_tx_wrote(void)
{
}

static void manifold_stdio_out_chars(const char *buf, int len)
{
    manifold_write_to(COM_TERM_ALL, buf, (size_t)len);
}

static void manifold_stdio_out_flush(void)
{
    while (manifold_tx_len())
        manifold_stdio_pump();
    manifold_uart_flush();
    com_telnet_flush();
}

static int manifold_stdio_in_chars(char *buf, int length)
{
    size_t count = com_stdin_read(buf, (size_t)length);
    return count ? (int)count : PICO_ERROR_NO_DATA;
}

static stdio_driver_t manifold_stdio_driver = {
    .out_chars = manifold_stdio_out_chars,
    .out_flush = manifold_stdio_out_flush,
    .in_chars = manifold_stdio_in_chars,
    .crlf_enabled = true,
};

void HOST_IN_FLASH_FUNC manifold_init(void)
{
#if RP6502_CONSOLE_DEBUG
    /* The debug console's block, which no boot clears, so a tool that asks
     * for pacing and reboots the RIA captures the boot paced. */
    static uint32_t __uninitialized_ram(manifold_dcon)[DCON_SIZE / 4];
    dcon_init(manifold_dcon, true, NULL);
#endif
    /* The Tx pin doubles as the VGA's backchannel. A VGA that stayed up while
     * the RIA reset may still be driving it, so the pin stays an input until
     * vga.c finds out who owns it. */
    gpio_pull_up(MANIFOLD_UART_TX_PIN);
    gpio_pull_up(MANIFOLD_UART_RX_PIN);
    gpio_init(MANIFOLD_UART_TX_PIN);
    gpio_set_function(MANIFOLD_UART_RX_PIN, GPIO_FUNC_UART);
    stdio_set_driver_enabled(&manifold_stdio_driver, true);
    uart_init(MANIFOLD_UART, MANIFOLD_UART_BAUD_RATE);
    /* Nothing waits here for a VGA that is starting: vga.c asks until it
     * answers, and clears what the UART took in before then. */
    manifold_uart_clear();
    hw_clear_bits(&uart_get_hw(MANIFOLD_UART)->rsr, UART_UARTRSR_BITS);
}

bool manifold_drained(void)
{
    return ria_uart_tx_empty() && !manifold_tx_len() && !RING_LEN(&manifold_uart_tx);
}

void manifold_flush(void)
{
    while (!ria_uart_tx_empty() || manifold_tx_len())
        manifold_stdio_pump();
    manifold_uart_flush();
    com_telnet_flush();
}

void HOST_IN_RAM_FUNC manifold_task(void)
{
    manifold_uart_drain_tx();

    manifold_tx_fanout();

    manifold_uart_drain_rx();

    if (ria_uart_rx_offer_ready())
        com_rx_stage();

    // Detect UART breaks.
    static uint32_t break_detect = 0;
    uint32_t current_break = uart_get_hw(MANIFOLD_UART)->rsr & UART_UARTRSR_BE_BITS;
    if (current_break)
        hw_clear_bits(&uart_get_hw(MANIFOLD_UART)->rsr, UART_UARTRSR_BITS);
    else if (break_detect)
        proc_break();
    break_detect = current_break;
    if (dcon_break())
        proc_break();
}

int manifold_putchar(int c)
{
    return putchar(c);
}
