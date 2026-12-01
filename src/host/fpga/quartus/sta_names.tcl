# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

# quartus_sta -t sta_names.tcl <project> [sdc ...] writes
# output_files/<project>.names.rpt: what the synthesis netlist matches for
# each register collection in the SDC files named, and for each target of
# the project's instance assignments. Quartus applies a constraint or an
# assignment to whatever its name matches, and when that is nothing it
# mostly says nothing, so sta_gate.py and assignment_gate.py judge these
# counts.
#
# It runs after quartus_map and before quartus_fit. The synthesis netlist
# is the design the RTL names, and the same on every fit: the fitter's
# physical synthesis copies and retimes registers as each placement asks,
# so a count of the fitted netlist moves between fits of the same RTL.
# Once the fitter has run, 17.0.2 ignores -post_map (Critical Warning
# 332199) and gives the fitted netlist, until quartus_map runs again; a
# synthesis node's location reads Unassigned, so a placed one fails this.
set project [lindex $quartus(args) 0]
set sdcs [lrange $quartus(args) 1 end]
project_open $project
create_timing_netlist -post_map

foreach_in_collection r [get_registers -nowarn *] {
    if {[get_node_info -location $r] ne "Unassigned"} {
        post_message -type error "sta_names.tcl: the netlist is placed, not\
            the synthesis netlist; run it between quartus_map and quartus_fit"
        project_close
        qexit -error
    }
    break
}

# A name matches a register, a port or a pin, or, as a hierarchy path, the
# cells under it. A bus's name matches its bits.
proc matches {name} {
    expr {[get_collection_size [get_keepers -nowarn $name]]
        + [get_collection_size [get_keepers -nowarn "$name\[*\]"]]
        + [get_collection_size [get_cells -nowarn "$name|*"]]}
}

set f [open output_files/$project.names.rpt w]
foreach sdc $sdcs {
    set in [open $sdc]
    set text [read $in]
    close $in
    set seen {}
    foreach {- pattern} [regexp -all -inline \
            {get_registers[\s\\]+\{([^\}]*)\}} $text] {
        # A collection split over lines is one pattern, as Tcl reads it.
        regsub -all {\s*\\\n\s*} $pattern " " pattern
        if {[lsearch -exact $seen $pattern] >= 0} continue
        lappend seen $pattern
        puts $f "collection;[get_collection_size\
            [get_registers -nowarn $pattern]];$pattern"
    }
}
set top [get_global_assignment -name TOP_LEVEL_ENTITY]
foreach_in_collection a [get_all_instance_assignments -name *] {
    lassign $a - from to name - entity
    # An assignment to another entity names paths inside each of its
    # instances; Quartus warns itself when that entity is not in the design.
    if {$entity ne "" && $entity ne $top} continue
    foreach target [list $from $to] {
        if {$target ne ""} {
            puts $f "assignment;[matches $target];$name;$target"
        }
    }
}
close $f

project_close
