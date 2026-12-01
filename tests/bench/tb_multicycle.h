/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_MULTICYCLE_H_
#define _TESTS_BENCH_TB_MULTICYCLE_H_

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

/* wiring.sdc gives every path into the 6502 four clocks: a register that
 * changes on edge L is captured correctly only if the 6502 captures on
 * none of L + 1 to L + 3. In simulation every flop takes its new value at
 * once, so nothing tears; this monitor checks the rule itself, clock by
 * clock, against the registers on a path into the 6502 that something
 * other than the 6502 changes: the RIA's cells, irq_pending and
 * irq_enabled, txf_wr, txf_rd and os_rx_valid, which the soft CPU, vsync
 * and the RW engine change; the open bus; sram's port B; held and resb;
 * and the jam's words.
 *
 * The bench calls step() after every clock edge with the machine as that
 * edge left it: the registers' new values and the enables of the cycle
 * that follows. A 6502 capture on the next edge is en with the 6502 out of
 * reset. The checks:
 * - state: a capture finds none of the watched registers changed on the
 *   three edges before it;
 * - held and resb's release: the same, against every edge the enable
 *   would capture on were it not for the hold, since held is part of the
 *   enable itself;
 * - sram: a soft CPU write of the 6502's RAM on edge W shows on port A
 *   on W and W + 1, so no capture on W + 1 to W + 4;
 * - jam: the jam loads on every edge with st_jam set before it, the last
 *   on st_jam's fall, and wiring.sdc times st_jam itself in one clock, so
 *   the jam's words and resb stay still on every edge from the first
 *   load to the last. */
struct tb_multicycle
{
    struct sample
    {
        bool en;      /* the 6502 captures on the next edge */
        bool pulse;   /* the enable before the hold masks it */
        bool resb;
        bool held;
        bool sram_we; /* the soft CPU writes the 6502's RAM on the next edge */
        bool st_jam;
        std::vector<uint8_t> state;
        std::vector<uint32_t> jam;
    };

    /* What each watched byte is, for the report. */
    std::vector<std::string> names;
    std::vector<sample> hist; /* the last four, oldest first */
    std::vector<long> writes; /* edges of sram writes not yet cleared */
    std::vector<uint32_t> jam_was;
    bool in_jam = false, resb_was = false;
    long clock = 0;
    long captures = 0;
    long sram_writes = 0;
    long violations = 0;
    /* Per watched byte, the violations it caused, for the self test. */
    std::vector<long> by_byte;

    void report(const char *what, long edge, int off)
    {
        if (violations++ < 8)
            fprintf(stderr, "  multicycle: %s changed on edge %ld, %d before "
                            "a capture\n", what, edge, off);
    }

    void step(const sample &s)
    {
        clock++;
        if (by_byte.size() != s.state.size())
            by_byte.assign(s.state.size(), 0);
        hist.push_back(s);
        if (hist.size() > 4)
            hist.erase(hist.begin());
        bool capture = s.en && s.resb;
        captures += capture;

        /* hist[3] is this edge's; a capture on the next edge E sees
         * changes on E - 1 (this edge), E - 2 and E - 3. */
        if (hist.size() == 4)
        {
            for (int k = 1; k < 4; k++)
            {
                const sample &a = hist[k - 1], &b = hist[k];
                int off = 4 - k; /* edges before E */
                if (capture)
                    for (size_t i = 0; i < b.state.size(); i++)
                        if (a.state[i] != b.state[i])
                        {
                            by_byte[i]++;
                            report(i < names.size() ? names[i].c_str() : "?",
                                   clock - off + 1, off);
                        }
                if (s.pulse)
                {
                    if (a.held != b.held)
                        report("held", clock - off + 1, off);
                    if (!a.resb && b.resb)
                        report("resb's release", clock - off + 1, off);
                }
            }
        }

        /* A write strobed now lands on the next edge, W; its byte shows on
         * port A on W and W + 1, so no capture on W + 1 to W + 4. */
        for (size_t i = 0; i < writes.size();)
        {
            long w = writes[i];
            if (capture && clock + 1 > w && clock + 1 <= w + 4)
                report("sram", w, (int)(clock + 1 - w));
            if (clock + 1 >= w + 4)
                writes.erase(writes.begin() + (long)i);
            else
                i++;
        }
        if (s.sram_we)
        {
            writes.push_back(clock + 1);
            sram_writes++;
        }

        /* in_jam: this edge was a load. */
        if (s.st_jam && !in_jam)
            jam_was = s.jam;
        else if (in_jam && s.jam != jam_was)
        {
            report("a jam word", clock, 0);
            jam_was = s.jam;
        }
        if (in_jam && s.resb != resb_was)
            report("resb in a jam", clock, 0);
        in_jam = s.st_jam;
        resb_was = s.resb;
    }
};

#endif /* _TESTS_BENCH_TB_MULTICYCLE_H_ */
