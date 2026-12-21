# Read-only inspection of both the AH state bits and bus-line registers.
proc report_ah_paths {} {
    set gp [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */gpib/inst/core/*}]
    set drivers [filter $gp {NAME =~ */pads/history_reg* || NAME =~ */pads/te_reg}]
    set ah [filter $gp {NAME =~ */core/FSM_sequential_ah_reg* || NAME =~ */core/ah_reg* ||
                        NAME =~ */core/ah_nrfd_reg || NAME =~ */core/ah_ndac_reg}]
    if {[llength $drivers]!=4 || [llength $ah]!=5} {error "unexpected AH inventory $ah"}
    set fd [open ah_groups.txt w]
    set pins [get_pins -of_objects $ah -filter {DIRECTION == IN && REF_PIN_NAME != C}]
    foreach obj $pins {
        set roots [all_fanin -flat -startpoints_only -only_cells -trace_arcs all -to $obj]
        set hits {}
        foreach src $drivers {
            if {[lsearch -exact $roots $src]>=0} {lappend hits [file tail $src]}
        }
        puts $fd "pin $obj [llength $hits] [join $hits ,]"
    }
    foreach src $drivers {
        regsub -all {[^a-z0-9]} [file tail $src] {} tag
        foreach mode {max min} {
            set name ah_${tag}_$mode
            set opts [list -from $src -to $pins -delay_type $mode -nworst 1 -max_paths 32]
            set paths [get_timing_paths -quiet {*}$opts]
            puts $fd "$name [llength $paths]"
            if {[llength $paths]} {
                report_timing {*}$opts -path_type full_clock_expanded -file $name.rpt
            }
        }
    }
    foreach mode {max min} {
        report_timing -to $pins -delay_type $mode -nworst 1 -max_paths 32 -path_type full_clock_expanded -file ah_all_$mode.rpt
    }
    close $fd
    puts "AH_PATHS_DONE"
}
report_ah_paths
