/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "vga/com/manifold.h"
#include "core/sys/ring.h"
#include "vga/usb/cdc.h"
#include "core/com/dcon.h"
#include <tusb.h>
#include <pico/stdlib.h>
#include <hardware/clocks.h>
#include <pico/stdio/driver.h>

static RING(char, MANIFOLD_IN_BUF_SIZE) manifold_in;

static RING(char, MANIFOLD_OUT_BUF_SIZE) manifold_out;

size_t manifold_in_free(void)
{
    return RING_AVAIL(&manifold_in);
}

bool manifold_in_empty(void)
{
    return !RING_LEN(&manifold_in);
}

void manifold_in_write(char ch)
{
    RING_PUT(&manifold_in, ch);
}

bool manifold_out_empty(void)
{
    return !RING_LEN(&manifold_out);
}

bool manifold_out_full(void)
{
    return !RING_AVAIL(&manifold_out);
}

char manifold_out_peek(void)
{
    return *RING_AT(&manifold_out, 0);
}

char manifold_out_read(void)
{
    char ch = 0;
    RING_GET(&manifold_out, &ch);
    return ch;
}

/* The console's terminal, which draw_init sets first of all; see drivers.h. */
static int (*manifold_term_out)(const char *buf, int len, bool force);

void manifold_set_term_out(int (*out_chars)(const char *buf, int len, bool force))
{
    manifold_term_out = out_chars;
}

void manifold_term_putc(char ch)
{
    manifold_term_out(&ch, 1, true);
}

/* OUT: a byte goes to the USB port, the debug console, and the console's
 * terminal. The USB port's ring is waited on for room, which cdc_task makes
 * or purges. The debug console never holds it: the RIA's UART has no flow
 * control, so it is built here with no pace. */
void manifold_out_write(char ch)
{
    while (!RING_PUT(&manifold_out, ch))
    {
        cdc_task();
        tud_task();
    }
    dcon_write(&ch, 1);
    manifold_term_out(&ch, 1, true);
}

/* What the VGA prints itself is one more source of OUT. */
static void manifold_stdio_out_chars(const char *buf, int length)
{
    for (int i = 0; i < length; i++)
        manifold_out_write(buf[i]);
}

void manifold_init(void)
{
#if RP6502_CONSOLE_DEBUG
    /* The debug console's block, which no boot clears; see dcon.h. A tool
     * that asks for pacing here is released at once. */
    static uint32_t __uninitialized_ram(manifold_dcon)[DCON_SIZE / 4];
    dcon_init(manifold_dcon, false, NULL);
#endif
    /* The UART runs from the USB PLL, so changing the system clock for a new
     * display never touches it. Resetting it after a reclock instead, with
     * the RIA part way through a burst of text, left the receiver out of step
     * with the bytes until the line next went idle. set_sys_clock_khz puts
     * clk_peri here too, unless PICO_CLOCK_ADJUST_PERI_CLOCK_WITH_SYS_CLOCK
     * is set. */
    clock_configure_undivided(clk_peri, 0,
                              CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLKSRC_PLL_USB,
                              USB_CLK_HZ);
    gpio_pull_up(MANIFOLD_UART_TX_PIN);
    gpio_pull_up(MANIFOLD_UART_RX_PIN);
    gpio_set_function(MANIFOLD_UART_TX_PIN, GPIO_FUNC_UART);
    gpio_set_function(MANIFOLD_UART_RX_PIN, GPIO_FUNC_UART);
    uart_init(MANIFOLD_UART_INTERFACE, MANIFOLD_UART_BAUDRATE);

    static stdio_driver_t stdio_driver = {
        .out_chars = manifold_stdio_out_chars,
        .crlf_enabled = true,
    };
    stdio_set_driver_enabled(&stdio_driver, true);
}

void manifold_set_uart_break(bool en)
{
    uart_set_break(MANIFOLD_UART_INTERFACE, en);
}

void manifold_task(void)
{
    // IN is sunk here to UART
    char ch;
    while (uart_is_writable(MANIFOLD_UART_INTERFACE) && RING_GET(&manifold_in, &ch))
        uart_get_hw(MANIFOLD_UART_INTERFACE)->dr = ch;

    // IN from the debug console joins the USB port's, and its break is a
    // break on the UART, held as long as a host holds one.
    while (manifold_in_free() && dcon_read(&ch, 1))
        manifold_in_write(ch);
    static absolute_time_t dcon_break_end;
    static bool dcon_breaking;
    if (dcon_break())
    {
        dcon_breaking = true;
        dcon_break_end = make_timeout_time_ms(100);
        manifold_set_uart_break(true);
    }
    else if (dcon_breaking && time_reached(dcon_break_end))
    {
        dcon_breaking = false;
        manifold_set_uart_break(false);
    }

    // OUT is sourced here from the UART
    while (uart_is_readable(MANIFOLD_UART_INTERFACE))
        manifold_out_write(uart_getc(MANIFOLD_UART_INTERFACE));
}
