# Check all 16 counter bits, independently of the global top ten.
proc report_t1_paths {} {
    set gp [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */gpib/inst/core/*}]
    set drivers [filter $gp {NAME =~ */pads/history_reg* || NAME =~ */pads/te_reg}]
    set regs [filter $gp {NAME =~ */core/t1_reg*}]
    if {[llength $drivers]!=4 || [llength $regs]!=16} {error "bad T1 inventory"}
    set fd [open t1_groups.txt w]
    set pins [get_pins -of_objects $regs -filter {DIRECTION == IN && REF_PIN_NAME != C}]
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
            set name t1_${tag}_$mode
            set opts [list -from $src -to $pins -delay_type $mode -nworst 1 -max_paths 48]
            set paths [get_timing_paths -quiet {*}$opts]
            puts $fd "$name [llength $paths]"
            if {[llength $paths]} {
                report_timing {*}$opts -path_type full_clock_expanded -file $name.rpt
            }
        }
    }
    foreach pin {D CE CLR} {
        set group [filter $pins "REF_PIN_NAME == $pin"]
        if {[llength $group]!=16} {error "missing T1 $pin"}
        foreach mode {max min} {
            report_timing -to $group -delay_type $mode -nworst 1 -max_paths 16 -path_type full_clock_expanded -file t1_all_${pin}_$mode.rpt
        }
    }
    if {[file tail [file dirname [pwd]]] in {nrfdpre t1pack t1dup t1pair t1local t1route t1hold}} {
        set map [open t1_distribution.txt w]
        foreach reg $regs {
            set net [get_nets -of_objects [get_pins $reg/CE]]
            set src [get_cells -of_objects [get_pins -leaf -of_objects $net -filter {DIRECTION == OUT}]]
            if {[llength $src]!=1 || [get_property REF_NAME $src] ne "LUT3"} {error "bad CE driver $src"}
            set inputs {}
            foreach pin {I0 I1 I2} {
                set wire [get_nets -of_objects [get_pins $src/$pin]]
                set driver [get_pins -leaf -of_objects $wire -filter {DIRECTION == OUT}]
                if {[llength $driver]!=1} {error "bad CE input $wire"}
                lappend inputs $driver
            }
            set sinks [get_pins -leaf -of_objects $net -filter {DIRECTION == IN}]
            puts $map "$reg [get_property LOC $reg] $src [get_property LOC $src] [get_property INIT $src] [llength $sinks] $inputs"
        }
        close $map
    }
    close $fd
    puts "T1_PATHS_DONE"
}
report_t1_paths
