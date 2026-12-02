/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The test's side of host/fpga/sw/mmio.h's seam, for the FPGA firmware's
 * own C built for the host with RP6502_MMIO_TEST: the register file and
 * the windows that mmio_at hands out. A register is a word the test sets
 * and the firmware reads, or writes and the test reads, unless the test
 * gives it a read or a write of its own:
 *
 * - A read function gives the register's word at each access, as a
 *   register that pops a queue does.
 * - A write function makes a register a command: the test is told each
 *   word the firmware writes there, before the firmware's next access
 *   of any register or window, or at mmio_test_settle. Bit 31 of a command
 *   register reads set, MMIO_TEST_UNWRITTEN, which no command of the
 *   firmware's carries, so a write of the word the register held is told
 *   too. The firmware masks what it reads of these, and never sees it.
 *
 * A window is the test's bytes at an address, which the firmware reaches
 * as memory from MMIO_AT's start. An address in neither is a register of
 * its own, 0 until something writes it. */

#ifndef _TESTS_HOST_FPGA_MMIO_TEST_H_
#define _TESTS_HOST_FPGA_MMIO_TEST_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MMIO_TEST_UNWRITTEN 0x80000000u

typedef uint32_t (*mmio_test_read_fn)(uint32_t addr);
typedef void (*mmio_test_write_fn)(uint32_t addr, uint32_t word);

/* Every register gone, and every window. */
void mmio_test_reset(void);

/* The word a read of addr gives, or the last the firmware wrote there. */
void mmio_test_set(uint32_t addr, uint32_t word);
uint32_t mmio_test_get(uint32_t addr);

/* addr's read and write functions, either NULL. */
void mmio_test_reg(uint32_t addr, mmio_test_read_fn read, mmio_test_write_fn write);

/* size bytes at addr are the test's bytes. */
void mmio_test_window(uint32_t addr, void *bytes, size_t size);

/* The firmware's last access, a write to a command register, is told now:
 * the test calls it after a call into the firmware, before it looks. */
void mmio_test_settle(void);

/* The address of a register or window as mmio.h or sw/bridge.h names it,
 * MMIO_TEST_ADDR(SD_CTL) or MMIO_TEST_ADDR(STAGE[0]), which reaches it
 * once, so the test takes the addresses before it gives any register a
 * read function. */
uint32_t mmio_test_last(void);
#define MMIO_TEST_ADDR(reg) ((void)(reg), mmio_test_last())

#ifdef __cplusplus
}
#endif

#endif /* _TESTS_HOST_FPGA_MMIO_TEST_H_ */
