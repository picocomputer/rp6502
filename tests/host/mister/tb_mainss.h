/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The DDR3 the core reaches, Main_MiSTer's side of it, and its port, as
 * the whole-core tests serve them.
 *
 * The DDR3 is the part gen/version.py keeps the core to, DDR_BASE to
 * DDR_END, a page of PAGE bytes kept for each that has been written, so
 * one never written reads 0. Its regions, version.py's map, are views
 * into it: the savestates' slots, the debug console's block, and the soft
 * CPU's block and the ROM slot.
 *
 * Main's part is its own, read from Main_MiSTer master, user_io.cpp's
 * parse_config, user_io_file_tx and process_ss, 2026-11-29 (src/host/mister
 * README.md, Savestates):
 * - Slot n is SLOT bytes at BASE + n * SLOT. Main's part starts at the
 *   first Load ROM, an FS entry's file: once the download has begun, and
 *   before the file's data, each slot is zeroed, filled from
 *   savestates/RP6502/<rom>_<n+1>.ss when there is one, the first from
 *   <rom>.ss when there is no <rom>_1.ss, and its word 0 set to all ones,
 *   which is what Main last saw of it. <rom> is the file's name less its
 *   last extension.
 * - From then on, about once a second, Main reads each slot's word 0, a
 *   counter, and word 1, a size in 32-bit words. A counter that differs
 *   from what it last saw is seen, and when the size is not 0 and the
 *   header and that many words fit the slot, the file is written with
 *   them, its old contents gone. Main tells the core nothing.
 * - A file whose F entry has an address, and which ends at or below
 *   DDR_END, Main copies into the DDR3 at that address itself, copy() here,
 *   and sends hps_io only its size. Any other comes through hps_io.
 * The file system the files are on is files, by name. The tests run Main's
 * poll every POLL clocks, far more often than Main does, which changes
 * nothing the core can see but the pace. With poll_each_write, Main's poll
 * also runs after every write to a slot, so it sees every state a slot's
 * header passes through.
 *
 * The port is sys_top's DDRAM, an Avalon slave on the HPS's bridge, a
 * 64-bit word at each address of the physical byte address over 8, with
 * a byte enable for each of its bytes and bursts of up to BURST_MAX words.
 * A command, a read or a burst's first word, is held WAIT clocks with
 * waitrequest and taken on the clock it is low, which takes its address
 * and burst count. Each later word of a write burst is taken on a clock
 * write is high and waitrequest low. A read's first word comes READ_LAG
 * clocks after it is taken, and each after it BEAT_GAP clocks after the
 * clock of the last, with readdatavalid, as the DDR3 held them when it was
 * taken. READ_LAG is the bench's median for one word at clk_sys, 50.4 MHz,
 * and BEAT_GAP the wiki's "typically one each clock cycle". With jitter,
 * each command is held 0 to JITTER_WAIT_MAX clocks, a write's later words
 * find waitrequest high one clock in four, a read's first word comes
 * JITTER_LAG_MIN to JITTER_LAG_MAX clocks after it is taken, the bench's
 * p99 to its worst, and its later words have gaps. A write at the word
 * address slow_at is held slow_wait clocks, which keeps it on the port as
 * long as a test needs.
 *
 * In front of the port is sysmem's f2sdram_safe_terminator, as the sys/
 * that src/host/mister/sys.pin pins has it: RESET, sys_top's reset_out,
 * which the core has as its RESET, reaches it through two flops of
 * clk_sys, and from the clock it shows high, it holds the port. It
 * finishes the core's write that it finds begun or not yet taken, with
 * every byte enable low, keeps a read not yet taken asked for until the
 * DDR3 takes it, and gives the DDR3 nothing the core asks for meanwhile;
 * waitrequest, readdatavalid and the word come to the core as ever. It
 * counts a burst's words by the clocks waitrequest is low, so a core that
 * left write low between them would lose its count. Once RESET is low it
 * lets the core have the port again, after the write it is finishing.
 * RESET is not of clk_sys, and the terminator's two flops are not the
 * core's, so on any edge of RESET they may see it a clock before or after
 * the core's do: with reset_skew -1 the terminator takes RESET through
 * one flop, and with 1 through three. The core takes RESET through the
 * two flops of its synchronizer, core_0 and core_1, and holds the port
 * from core_1's rise until a clock after its fall (mister_ddr), which
 * core_hold_was models: the hold as of the clock before.
 *
 * Guards, which every test expects to stay 0:
 * - outside counts commands at an address outside DDR_BASE to DDR_END, or
 *   of a burst count of 0 or past BURST_MAX.
 * - in_flight_at_reset counts the core's writes cut short: those the
 *   terminator finished, whose bytes never landed, and a write burst the
 *   core left for a read before its last word.
 * - while_reset counts commands the core asks for while the terminator
 *   holds the port, none of which reach the DDR3, but those swallowed_rd
 *   and swallowed_wr count. One asked for on the clock it takes the port
 *   is the terminator's to see through, as one asked for before.
 *
 * swallowed_rd and swallowed_wr count the commands the design lets the
 * terminator swallow: those the core issued with its hold still down,
 * under RESET, as the terminator, seeing RESET a clock first, took the
 * port. A read swallowed gets no words, and mister_ddr abandons it when
 * its hold ends. */

#ifndef _TESTS_HOST_MISTER_TB_MAINSS_H_
#define _TESTS_HOST_MISTER_TB_MAINSS_H_

#include "mister_version.h"
#include "tb_snap.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

struct tb_mainss
{
    static constexpr uint32_t DDR_BASE = MISTER_DDR_BASE;
    static constexpr uint32_t DDR_END = MISTER_DDR_END;
    static constexpr uint32_t PAGE = 4096;
    static constexpr uint32_t BASE = MISTER_SS_BASE;
    static constexpr uint32_t SLOT = MISTER_SS_SLOT;
    static constexpr uint32_t SLOTS = 4;
    static constexpr uint32_t DCON_BASE = MISTER_DCON_BASE;
    static constexpr uint32_t DCON_MAX = MISTER_DCON_MAX;
    static constexpr int WAIT = 2;
    static constexpr int READ_LAG = 14;
    static constexpr int BEAT_GAP = 0;
    static constexpr int JITTER_WAIT_MAX = 6;
    static constexpr int JITTER_LAG_MIN = 12;
    static constexpr int JITTER_LAG_MAX = 26;
    static constexpr int BURST_MAX = 128;
    static constexpr long POLL = 200000;

    /* The port, as the core drives it and as it is answered. */
    struct port
    {
        uint32_t addr;
        uint64_t din;
        uint8_t be;
        uint8_t burstcnt;
        bool rd, we;
        bool busy;
        uint64_t dout;
        bool ready;
    };

    /* The DDR3: (address - DDR_BASE) / PAGE to the page. */
    std::map<uint32_t, std::vector<uint8_t>> pages;

    /* What Main last saw of each slot's counter. The rom is empty until
     * the first Load ROM, before which Main does nothing. */
    std::vector<uint32_t> seen = std::vector<uint32_t>(SLOTS, 0);
    std::string rom;
    long poll_in = POLL;
    bool poll_each_write = false;

    /* savestates/RP6502/ on the card. */
    std::vector<std::string> names;
    std::vector<std::vector<uint8_t>> files;

    /* The DDR3's side of the port: the clock, the command held and for
     * how long, the write burst's next address and its words still to
     * come, and the read words on their way, each with its clock. */
    struct beat
    {
        long due;
        uint64_t data;
    };
    bool jitter = false;
    int reset_skew = 0;
    uint32_t slow_at = UINT32_MAX;
    int slow_wait = 0;
    uint64_t rng = 0x9E3779B97F4A7C15ull;
    long now = 0;
    int held = 0, hold = 0;
    uint32_t wr_at = 0;
    int wr_left = 0;
    std::vector<beat> beats;
    uint64_t dout = 0;

    /* The terminator, its registers as f2sdram_safe_terminator.sv names
     * them. */
    struct terminator
    {
        bool reset_x = true, reset_0 = true, reset_1 = true;
        bool init_reset_deasserted = false, lock_stage = false;
        bool state_write = false;
        uint8_t write_burstcounter = 0, write_burstcount_latch = 0;
        uint32_t write_address_latch = 0;
        uint8_t write_terminate_counter = 0, burstcount_latch = 0;
        uint32_t address_latch = 0;
        bool terminating = false, read_terminating = false;
        bool write_terminating = false;
    } term;

    /* The core's commands, for the guards: one asked for and not yet
     * taken, and the words of its write burst still to come. */
    bool core_asked = false;
    int core_wr_left = 0;
    /* The core's synchronizer of RESET and its hold, on the last clock
     * and the one before; both start high, as the synchronizer does. */
    bool core_0 = true, core_1 = true, core_q = true;
    bool core_hold_was = true;

    /* What the core and Main did. */
    long written = 0;    /* files Main wrote */
    long outside = 0;
    long in_flight_at_reset = 0;
    long while_reset = 0;
    long swallowed_rd = 0, swallowed_wr = 0;
    long reads = 0, writes = 0;           /* words, but the console's */
    long dcon_reads = 0, dcon_writes = 0; /* the console's words */
    long partial = 0;    /* slot words written with a byte enable low */

    template <typename S> void io(S &s)
    {
        tb_snap_io(s, pages);
        tb_snap_io(s, seen);
        tb_snap_io(s, rom);
        tb_snap_io(s, poll_in);
        tb_snap_io(s, poll_each_write);
        tb_snap_io(s, names);
        tb_snap_io(s, files);
        tb_snap_io(s, jitter);
        tb_snap_io(s, reset_skew);
        tb_snap_io(s, slow_at);
        tb_snap_io(s, slow_wait);
        tb_snap_io(s, rng);
        tb_snap_io(s, now);
        tb_snap_io(s, held);
        tb_snap_io(s, hold);
        tb_snap_io(s, wr_at);
        tb_snap_io(s, wr_left);
        tb_snap_io(s, beats);
        tb_snap_io(s, dout);
        tb_snap_io(s, term);
        tb_snap_io(s, core_asked);
        tb_snap_io(s, core_wr_left);
        tb_snap_io(s, core_0);
        tb_snap_io(s, core_1);
        tb_snap_io(s, core_q);
        tb_snap_io(s, core_hold_was);
        tb_snap_io(s, swallowed_rd);
        tb_snap_io(s, swallowed_wr);
        tb_snap_io(s, written);
        tb_snap_io(s, outside);
        tb_snap_io(s, in_flight_at_reset);
        tb_snap_io(s, while_reset);
        tb_snap_io(s, reads);
        tb_snap_io(s, writes);
        tb_snap_io(s, dcon_reads);
        tb_snap_io(s, dcon_writes);
        tb_snap_io(s, partial);
    }

    /* The byte at a DDR3 address, and a run of them. */
    uint8_t byte(uint32_t a) const
    {
        auto p = pages.find((a - DDR_BASE) / PAGE);
        return p == pages.end() ? 0 : p->second[(a - DDR_BASE) % PAGE];
    }
    std::vector<uint8_t> read(uint32_t a, size_t len) const
    {
        std::vector<uint8_t> out(len);
        for (size_t i = 0; i < len; i++)
            out[i] = byte(a + (uint32_t)i);
        return out;
    }
    void put(uint32_t a, uint8_t v)
    {
        std::vector<uint8_t> &p = pages[(a - DDR_BASE) / PAGE];
        if (p.empty())
            p.resize(PAGE, 0);
        p[(a - DDR_BASE) % PAGE] = v;
    }
    void write(uint32_t a, const std::vector<uint8_t> &bytes)
    {
        for (size_t i = 0; i < bytes.size(); i++)
            put(a + (uint32_t)i, bytes[i]);
    }
    /* len bytes of 0 from a, whole pages let go. */
    void zero(uint32_t a, size_t len)
    {
        uint32_t end = a + (uint32_t)len;
        while (a < end)
        {
            uint32_t off = (a - DDR_BASE) % PAGE;
            if (off == 0 && end - a >= PAGE)
            {
                pages.erase((a - DDR_BASE) / PAGE);
                a += PAGE;
            }
            else
                put(a++, 0);
        }
    }

    /* The file of that name, or null. */
    const std::vector<uint8_t> *file(const std::string &name) const
    {
        for (size_t i = 0; i < names.size(); i++)
            if (names[i] == name)
                return &files[i];
        return nullptr;
    }

    void put(const std::string &name, const std::vector<uint8_t> &bytes)
    {
        for (size_t i = 0; i < names.size(); i++)
            if (names[i] == name)
            {
                files[i] = bytes;
                return;
            }
        names.push_back(name);
        files.push_back(bytes);
    }

    /* The name of slot n's file (0 to 3), for the ROM file rom_file. */
    static std::string name_of(const std::string &rom_file, uint32_t n)
    {
        std::string base = rom_file.substr(0, rom_file.rfind('.'));
        return base + "_" + std::to_string(n + 1) + ".ss";
    }

    uint32_t word0(uint32_t n) const
    {
        uint32_t v;
        memcpy(&v, read(BASE + n * SLOT, 4).data(), 4);
        return v;
    }
    uint32_t word1(uint32_t n) const
    {
        uint32_t v;
        memcpy(&v, read(BASE + n * SLOT + 4, 4).data(), 4);
        return v;
    }

    /* The bytes of slot n from byte at, len of them. */
    std::vector<uint8_t> bytes(uint32_t n, size_t at, size_t len) const
    {
        return read(BASE + n * SLOT + (uint32_t)at, len);
    }

    /* Main's process_ss for a Load ROM of rom_file, before its data. */
    void load_rom(const std::string &rom_file)
    {
        rom = rom_file;
        std::string base = rom_file.substr(0, rom_file.rfind('.'));
        for (uint32_t n = 0; n < SLOTS; n++)
        {
            uint32_t at = BASE + n * SLOT;
            zero(at, SLOT);
            seen[n] = UINT32_MAX;
            const std::vector<uint8_t> *f = file(name_of(rom_file, n));
            if (!f && n == 0)
                f = file(base + ".ss");
            if (f)
                write(at, std::vector<uint8_t>(
                              f->begin(),
                              f->begin() + std::min<size_t>(f->size(), SLOT)));
            write(at, {0xFF, 0xFF, 0xFF, 0xFF});
        }
        poll_in = POLL;
    }

    /* Main's copy of a file into the DDR3 at addr, as user_io_file_tx makes
     * it for an F entry with an address. */
    void copy(uint32_t addr, const std::vector<uint8_t> &file)
    {
        write(addr, file);
    }

    /* Main's poll, from its loop. */
    void poll()
    {
        if (rom.empty() || --poll_in > 0)
            return;
        poll_in = POLL;
        scan();
    }

    /* What Main's poll does at each slot. */
    void scan()
    {
        for (uint32_t n = 0; n < SLOTS; n++)
        {
            uint32_t count = word0(n), size = word1(n);
            if (count == seen[n])
                continue;
            seen[n] = count;
            if (size && ((uint64_t)size + 2) * 4 <= SLOT)
            {
                put(name_of(rom, n), bytes(n, 0, ((size_t)size + 2) * 4));
                written++;
            }
        }
    }

    /* A number from 0 to n - 1, xorshift64*. */
    uint32_t draw(uint32_t n)
    {
        rng ^= rng >> 12;
        rng ^= rng << 25;
        rng ^= rng >> 27;
        return (uint32_t)((rng * 0x2545F4914F6CDD1Dull) >> 32) % n;
    }

    /* The port for the next clock edge, from the core's outputs now and
     * RESET: p's busy, dout and ready, as the terminator passes them. */
    void step(port &p, bool reset)
    {
        now++;
        terminator &t = term;
        /* What reaches the DDR3 this clock. */
        port m = p;
        if (t.terminating)
        {
            m.burstcnt = t.burstcount_latch;
            m.addr = t.address_latch;
            m.rd = t.read_terminating;
            m.we = t.write_terminating;
            m.be = 0;
        }
        p.ready = false;
        if (!beats.empty() && beats.front().due <= now)
        {
            p.ready = true;
            dout = beats.front().data;
            beats.erase(beats.begin());
        }
        p.dout = dout;
        p.busy = ddr3(m);

        /* The guards, on what the core asked for. A command on the port now
         * was issued on the clock before, under the hold of then. */
        bool cmd = p.rd || (p.we && core_wr_left == 0);
        if (cmd && !core_asked && t.terminating)
        {
            if (reset && !core_hold_was)
                (p.rd ? swallowed_rd : swallowed_wr)++;
            else
                while_reset++;
        }
        core_hold_was = core_1 || core_q;
        if (p.we && core_wr_left > 0)
            core_wr_left -= !p.busy;
        else if (cmd)
        {
            core_asked = p.busy;
            if (!p.busy && p.we)
                core_wr_left = p.burstcnt - 1;
        }

        terminate(p, p.busy);
        /* reset_x follows RESET whatever the skew, so a test may set the
         * skew at any time without a stale RESET coming out of it. */
        bool in = reset_skew > 0 ? t.reset_x : reset;
        t.reset_x = reset;
        t.reset_1 = reset_skew < 0 ? in : t.reset_0;
        t.reset_0 = in;
        core_q = core_1;
        core_1 = core_0;
        core_0 = reset;
    }

    /* The DDR3's side of a clock: whether it holds what m asks, taking it
     * when not. */
    bool ddr3(const port &m)
    {
        if (wr_left > 0 && m.rd)
        {
            in_flight_at_reset++;
            wr_left = 0;
        }
        if (wr_left > 0)
        {
            if (!m.we || (jitter && draw(4) == 0))
                return m.we;
            store(wr_at++, m.din, m.be);
            wr_left--;
            return false;
        }
        if (!m.rd && !m.we)
            return false;
        if (held == 0)
            hold = m.we && m.addr == slow_at ? slow_wait
                   : jitter                  ? (int)draw(JITTER_WAIT_MAX + 1)
                                             : WAIT;
        if (held < hold)
        {
            held++;
            return true;
        }
        held = 0;
        uint64_t first = (uint64_t)m.addr * 8;
        uint64_t end = first + (uint64_t)m.burstcnt * 8;
        bool fits = m.burstcnt >= 1 && m.burstcnt <= BURST_MAX &&
                    first >= DDR_BASE && end <= DDR_END;
        if (!fits)
            outside++;
        if (m.we)
        {
            if (fits)
            {
                store(m.addr, m.din, m.be);
                wr_at = m.addr + 1;
                wr_left = m.burstcnt - 1;
            }
            return false;
        }
        long due = std::max(now + (jitter ? JITTER_LAG_MIN +
                                     (long)draw(JITTER_LAG_MAX -
                                                JITTER_LAG_MIN + 1)
                                          : READ_LAG),
                            beats.empty() ? 0 : beats.back().due + 1);
        for (int i = 0; i < m.burstcnt; i++)
        {
            uint32_t w = m.addr + (uint32_t)i;
            bool dc = in_dcon(w);
            dcon_reads += dc;
            reads += !dc;
            uint64_t v = 0;
            for (int b = 0; fits && b < 8; b++)
                v |= (uint64_t)byte(w * 8 + b) << (8 * b);
            beats.push_back({due, v});
            due += 1 + BEAT_GAP +
                   (jitter && draw(4) == 0 ? (long)draw(3) + 1 : 0);
        }
        return false;
    }

    static bool in_dcon(uint32_t w)
    {
        return (uint64_t)w * 8 - DCON_BASE < DCON_MAX;
    }

    static bool in_slots(uint32_t w)
    {
        return (uint64_t)w * 8 - BASE < (uint64_t)SLOTS * SLOT;
    }

    /* A word written at word address w with the bytes be names. */
    void store(uint32_t w, uint64_t din, uint8_t be)
    {
        bool dc = in_dcon(w);
        dcon_writes += dc;
        writes += !dc;
        partial += in_slots(w) && be != 0xFF;
        for (int b = 0; b < 8; b++)
            if (be >> b & 1)
                put(w * 8 + b, (uint8_t)(din >> (8 * b)));
        if (poll_each_write && in_slots(w) && !rom.empty())
            scan();
    }

    /* f2sdram_safe_terminator's registers at the clock edge, from the
     * core's side of the port, s, and the DDR3's waitrequest. */
    void terminate(const port &s, bool waitrequest)
    {
        terminator &t = term;
        bool rst = t.reset_1;
        uint8_t burstcount = s.burstcnt;
        bool valid_non_burst_write = !t.state_write && s.we &&
                                     burstcount == 1 && !waitrequest;
        bool burst_write_end =
            t.state_write &&
            t.write_burstcounter == (uint8_t)(t.write_burstcount_latch - 1);
        bool next_state_write =
            !t.state_write ? !valid_non_burst_write && s.we
                           : !burst_write_end;
        bool burst_write_start = !t.state_write && next_state_write;
        bool valid_write_data = t.state_write && !waitrequest;
        bool on_write_transaction = t.state_write && next_state_write;
        bool on_start_write_transaction = burst_write_start;
        terminator n = t;

        if (!rst)
            n.init_reset_deasserted = true;
        if (rst)
        {
            if (t.init_reset_deasserted)
                n.lock_stage = true;
        }
        else
            n.lock_stage = false;

        n.state_write = next_state_write;
        if (burst_write_start)
        {
            n.write_burstcounter = waitrequest ? 0 : 1;
            n.write_burstcount_latch = burstcount;
            n.write_address_latch = s.addr;
        }
        else if (valid_write_data)
            n.write_burstcounter = t.write_burstcounter + 1;

        if (rst)
        {
            if (t.init_reset_deasserted)
            {
                if (!t.lock_stage)
                {
                    n.burstcount_latch = burstcount;
                    n.address_latch = s.addr;
                    n.terminating = true;
                    if (on_write_transaction)
                    {
                        n.write_terminating = true;
                        n.burstcount_latch = t.write_burstcount_latch;
                        n.address_latch = t.write_address_latch;
                        n.write_terminate_counter =
                            waitrequest ? t.write_burstcounter
                                        : t.write_burstcounter + 1;
                        in_flight_at_reset++;
                    }
                    else if (on_start_write_transaction)
                    {
                        n.write_terminating = true;
                        n.write_terminate_counter = waitrequest ? 0 : 1;
                        in_flight_at_reset++;
                    }
                    else if (s.rd && waitrequest)
                        n.read_terminating = true;
                }
                else if (!waitrequest)
                    n.read_terminating = false;
            }
        }
        else
        {
            if (!t.write_terminating)
                n.terminating = false;
            n.read_terminating = false;
        }

        if (t.write_terminating)
        {
            if (!waitrequest)
                n.write_terminate_counter = t.write_terminate_counter + 1;
            if (t.write_terminate_counter ==
                (uint8_t)(t.burstcount_latch - 1))
                n.write_terminating = false;
        }
        n.reset_x = t.reset_x;
        n.reset_0 = t.reset_0;
        n.reset_1 = t.reset_1;
        t = n;
    }

    /* The debug console's block, as the tool on MiSTer's Linux reads and
     * writes it: a byte, a word, or a run of bytes at an offset. */
    uint8_t dcon_byte(uint32_t off) const { return byte(DCON_BASE + off); }
    void dcon_put(uint32_t off, uint8_t v) { put(DCON_BASE + off, v); }
    std::vector<uint8_t> dcon_bytes(uint32_t off, size_t len) const
    {
        return read(DCON_BASE + off, len);
    }
    uint32_t dcon_word(uint32_t off) const
    {
        uint32_t v;
        memcpy(&v, dcon_bytes(off, 4).data(), 4);
        return v;
    }
    void dcon_set(uint32_t off, uint32_t v)
    {
        uint8_t b[4];
        memcpy(b, &v, 4);
        write(DCON_BASE + off, std::vector<uint8_t>(b, b + 4));
    }
};

#endif /* _TESTS_HOST_MISTER_TB_MAINSS_H_ */
