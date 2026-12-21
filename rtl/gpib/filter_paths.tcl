# Extract each filter separately. gp_to_turn only reports the worst source per endpoint.
proc report_filter_paths {} {
    set gp [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */gpib/inst/core/*}]
    set te [filter $gp {NAME =~ */pads/te_reg}]
    set d [get_pins -of_objects $te -filter {REF_PIN_NAME == D}]
    if {[llength $d]!=1} {error "missing TE/D"}
    set cone [all_fanin -flat -only_cells -to $d]
    set lut [filter $cone {REF_NAME =~ LUT*}]
    if {[llength $lut]!=1} {error "unexpected request logic: $lut"}
    set fd [open filter_groups.txt w]
    puts $fd "te $te [get_property LOC $te]"
    puts $fd "request $lut [get_property LOC $lut]"
    foreach name {ifc atn} {
        set q [filter $gp "NAME =~ */core/f_${name}/q_reg"]
        set sync [filter $gp "NAME =~ */core/${name}_sy_reg?1?"]
        set first [filter $gp "NAME =~ */core/${name}_sy_reg?0?"]
        if {[llength $q]!=1 || [lsearch -exact $cone $q]<0 ||
            [llength $sync]!=1 || [llength $first]!=1} {error "missing $name filter chain"}
        puts $fd "$name $q [get_property LOC $q]"
        foreach {group src dst} [list pair $first $sync input $sync $q output $q $d] {
            foreach mode {max min} {
                set key filter_${name}_${group}_$mode
                set opts [list -from $src -to $dst -delay_type $mode -max_paths 1]
                if {![llength [get_timing_paths -quiet {*}$opts]]} {error "missing $key"}
                report_timing {*}$opts -path_type full_clock_expanded -file $key.rpt
            }
        }
    }
    close $fd
    puts "FILTER_PATHS_DONE"
}
report_filter_paths
