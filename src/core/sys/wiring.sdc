# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# The 6502 takes a new state only on the PHI2 enable, except in reset
# and on st_jam, and phi2.sv keeps consecutive enables at least six
# clk_sys clocks apart. A clock is calm when the 6502 captures on none of
# the three edges after it; phi2.sv says which are, from a line of four
# registers that holds each enable four clocks ahead. Every register with
# a path into the 6502 changes only on a calm clock, so every such path
# has the four clocks the multicycle below grants:
#
# - The 6502, the VIA and the open bus change on the enable's edge, which
#   is calm.
# - sram's port A takes the 6502's address on the enable's edge and the
#   edge after, and the soft CPU's writes reach port B only on a clock
#   whose next is calm too, as port A shows them a clock later.
# - The RIA's registers change on the enable's edge or the one after, on
#   a calm clock for vsync and the RW engine's refills, or on a soft CPU
#   access, which wiring.sv takes only on a clock whose next is calm too,
#   as a write of the interrupt or the xstack's pointer shows a clock
#   later.
# - The 6502's reset is released by such an access.
# - The machine's hold starts only on a calm clock, and the 6502's first
#   capture after it ends is five clocks later.
# - The savestate jam loads the 6502 on four edges with the enable low,
#   from words the soft CPU wrote before the JAM; it cannot change them,
#   or RESB, until the last load has passed, so that load is the one these
#   four clocks check.
#
# Two paths say when the 6502 captures, and are not: phi2_pulse rises on
# the edge before a capture, and st_jam rises on the edge before the
# jam's first load and falls on its last, and both are timed in one
# clock below, so no capture or load comes after one the RTL ends. The
# machine's other paths are timed in one clock, but for XRAM's below.
#
# The host's SDC creates the clocks and derives their uncertainty.

# XRAM's port A data registers are on clk_a2 but take a word only on the
# first of its two edges after the machine's, the one xram.sv's ph gate
# names, so what the machine's registers read was launched 12.4 ns before
# their edge and not 2.5. The hold check stays on the edges the data
# really moves on.
set_multicycle_path -setup -start -from [get_registers \
    {*xram:xram|xram_f_rdata[*] *xram:xram|xram_s_rdata[*]}] 2
set_multicycle_path -hold  -start -from [get_registers \
    {*xram:xram|xram_f_rdata[*] *xram:xram|xram_s_rdata[*]}] 1

set_multicycle_path -setup -to [get_registers {*cpu:*}] 4
set_multicycle_path -hold  -to [get_registers {*cpu:*}] 3
set_multicycle_path -setup -from [get_registers {*phi2:phi2|phi2_pulse}] \
    -to [get_registers {*cpu:*}] 1
set_multicycle_path -hold  -from [get_registers {*phi2:phi2|phi2_pulse}] \
    -to [get_registers {*cpu:*}] 0
set_multicycle_path -setup -from [get_registers {*wiring:machine|st_jam}] \
    -to [get_registers {*cpu:*}] 1
set_multicycle_path -hold  -from [get_registers {*wiring:machine|st_jam}] \
    -to [get_registers {*cpu:*}] 0
