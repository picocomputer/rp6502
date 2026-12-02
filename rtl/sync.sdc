# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# sync.sv's first flop takes a value from another clock or from a pin, so
# the path into it is not timed. Behind the cut the timing analyzer's Auto
# synchronizer identification finds each chain by itself; a bound in place
# of the cut would hide it. A host whose Gray-coded values cross through
# sync.sv keeps their bits within a period of each other with
# set_net_delay, which the cut leaves in force.
set_false_path -to [get_registers {*|sync:*|stage[0][*]}]
