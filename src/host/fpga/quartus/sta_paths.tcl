# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

# quartus_sta -t sta_paths.tcl <project> writes, beside the fit's reports
# in output_files/:
# - <project>.paths.rpt, the worst paths of every corner, which
#   sta_gate.py shows when a corner does not close;
# - <project>.netdelay.rpt, every corner's set_net_delay results, which
#   the timing analyzer's own report leaves out;
# - <project>.meta.rpt, the synchronizer chains the analyzer found;
# - <project>.sync.rpt, the first flop of each of sync.sv's chains.
# sta_gate.py judges the last three. The names report, of the synthesis
# netlist, is sta_names.tcl's.
set project [lindex $quartus(args) 0]
project_open $project
create_timing_netlist
read_sdc
update_timing_netlist

set out output_files/$project.paths.rpt
set nd output_files/$project.netdelay.rpt
file delete $out $nd

foreach_in_collection oc [get_available_operating_conditions] {
    set_operating_conditions $oc
    update_timing_netlist
    report_timing -hold -npaths 5 -append -file $out
    report_timing -setup -npaths 3 -append -file $out
    report_timing -recovery -npaths 2 -append -file $out
    report_timing -removal -npaths 2 -append -file $out
    report_net_delay -append -file $nd
}
# A project with no set_net_delay still gets the file, so the gate can
# tell an empty report from a missing one.
close [open $nd a]

report_metastability -nchains 100000 -file output_files/$project.meta.rpt

set f [open output_files/$project.sync.rpt w]
foreach_in_collection r [get_registers -nowarn {*|sync:*|stage[0][*]}] {
    puts $f [get_node_info -name $r]
}
close $f

project_close
