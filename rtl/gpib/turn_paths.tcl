# Extract the half-cycle matrix independently of the global top ten.
proc report_turn_paths {} {
    set gp [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */gpib/inst/core/*}]
    set drivers [filter $gp {NAME =~ */pads/history_reg* || NAME =~ */pads/te_reg}]
    set payload [filter $gp {NAME =~ */core/src_byte_reg* || NAME =~ */core/src_eoi_reg || NAME =~ */core/src_poll_reg}]
    set others [filter $gp {NAME =~ */core/sh_reg* || NAME =~ */core/FSM_sequential_ah_reg* || NAME =~ */core/ah_reg* || NAME =~ */core/t1_reg*}]
    set ce [get_pins -of_objects $payload -filter {REF_PIN_NAME == CE}]
    if {[llength $drivers]!=4 || [llength $ce]!=10 || [llength $others]!=22} {
        error "unexpected GPIB direction or payload registers"
    }
    set fd [open turn_groups.txt w]
    foreach cell [concat $drivers $payload $others] {
        puts $fd "reg $cell [get_property LOC $cell]"
    }
    foreach src $drivers {
        set tag [file tail $src]
        regsub -all {[^a-z0-9]} $tag {} tag
        foreach mode {max min} {
            set name turn_${tag}_$mode
            set opts [list -from $src -to $ce -delay_type $mode -nworst 1 -max_paths 10]
            set paths [get_timing_paths -quiet {*}$opts]
            puts $fd "$name [llength $paths]"
            if {[llength $paths]} {
                report_timing {*}$opts -path_type full_clock_expanded -file $name.rpt
            }
        }
    }
    close $fd
    puts "TURN_PATHS_DONE"
}
report_turn_paths
