/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "Vwiring.h"
#include "Vwiring___024root.h"

#include "tb_fork.h"
#include "tb_machine.h"
#include "tb_rom.h"
#include "xreg_console.h"

#include <cstring>
#include <string>
#include <vector>

static Vwiring *dut;

UTEST(xregs, the_program_reaches_the_devices)
{
    std::vector<uint8_t> rom;
    ASSERT_TRUE(tb_rom_read(XREG_ROM, rom));

    int strikes = 0;
    size_t struck_at = 0;
    bool bel_gate_prev = false;
    std::string console;
    ASSERT_TRUE(tb_load_each(dut, rom, nullptr, [&] {
        const bool bg = dut->rootp->wiring__DOT__psg__DOT__ch_adsr[8] != 0;
        if (!bel_gate_prev && bg)
        {
            strikes++;
            struck_at = console.size();
        }
        bel_gate_prev = bg;
        if (dut->wiring_rv_tx_valid)
            console.push_back((char)dut->wiring_rv_tx_data);
    }));

    /* What the program prints, as the emulator prints it, after the
     * terminal's reset, which a start after another program sends first. */
    ASSERT_GE(console.size(), sizeof xreg_console);
    ASSERT_EQ(memcmp(console.data() + console.size() - sizeof xreg_console,
                     xreg_console, sizeof xreg_console),
              0);

    /* The program sends many BELs with the bell muted and unmutes it for its
     * last byte, so the bell strikes once, for that byte. The terminal has a
     * byte before the console does. */
    ASSERT_EQ(strikes, 1);
    ASSERT_EQ(struck_at, console.size() - 1);

    /* The program points the PSG at 0x8000 and then the OPL at 0xF000,
     * and the two sound together. */
    ASSERT_EQ(dut->rootp->wiring__DOT__psg__DOT__xaddr, 0x8000);
    ASSERT_TRUE(dut->rootp->wiring__DOT__opl__DOT__enabled);
    ASSERT_EQ(dut->rootp->wiring__DOT__opl__DOT__xaddr, 0xF000);

    /* The scanline program's arrays are indexed by line * 4 + plane. Mode 3
     * is set on plane 0 over the whole of canvas 1, which is 240 lines tall,
     * so lines 0 to 239 hold a fill entry and line 240 holds none. */
    auto *r = dut->rootp;
    ASSERT_EQ(r->wiring__DOT__vga__DOT__prog__DOT__canvas_shadow, 1);
    ASSERT_EQ(r->wiring__DOT__vga__DOT__prog__DOT__fill_e[0],
              0x80000000u | (3u << 16));
    ASSERT_EQ(r->wiring__DOT__vga__DOT__prog__DOT__fill_c[0], 0x1000);
    ASSERT_EQ(r->wiring__DOT__vga__DOT__prog__DOT__fill_e[239 * 4],
              0x80000000u | (3u << 16));
    ASSERT_EQ(r->wiring__DOT__vga__DOT__prog__DOT__fill_e[240 * 4], 0u);

    /* spr_e keeps the enable in bit 19, the mode in bits 18 to 16 and the
     * attribute in bits 15 to 0. spr_c keeps the descriptor count in bits
     * 31 to 16 and the config address in bits 15 to 0. */
    ASSERT_EQ(r->wiring__DOT__vga__DOT__prog__DOT__spr_e[100 * 4 + 1],
              (1u << 19) | (4u << 16));
    ASSERT_EQ(r->wiring__DOT__vga__DOT__prog__DOT__spr_c[100 * 4 + 1],
              (3u << 16) | 0x2000u);
    ASSERT_EQ(r->wiring__DOT__vga__DOT__prog__DOT__spr_e[100 * 4 + 2],
              (1u << 19) | (5u << 16) | 10u);
    ASSERT_EQ(r->wiring__DOT__vga__DOT__prog__DOT__spr_c[100 * 4 + 2],
              (2u << 16) | 0x3000u);
}

static bool boot()
{
    dut = new Vwiring;
    return tb_boot_idle(dut);
}

TB_FORK_MAIN(boot)
