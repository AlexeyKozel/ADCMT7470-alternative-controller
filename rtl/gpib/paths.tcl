# Read-only post-route inspection. Called in a margin_routed checkpoint.
set sysfd [open system_groups.txt w]
set system_reset [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */rst_ps7_50M/U0/ACTIVE_LOW_PR_OUT_DFF*.FDRE_PER_N}]
if {[llength $system_reset]!=1} {error "peripheral reset source missing"}
set groups {}
set phy [get_cells -quiet -hier -filter {IS_SEQUENTIAL && NAME =~ */gpib/inst/*}]
foreach block {afe ps7_axi_periph axi_dma gpib bus_fixture} {
    set cells [get_cells -quiet -hier -filter "IS_SEQUENTIAL && NAME =~ */$block/*"]
    if {![llength $cells]} {continue}
    set sites [get_sites -quiet -of_objects $cells]
    set coords [get_property LOC $cells]
    puts $sysfd "block $block [llength $cells] [llength $sites]"
    foreach region [get_clock_regions -quiet -of_objects $sites] {
        set locations [get_sites -quiet -of_objects $region -filter {IS_USED == 1}]
        set shared [lsort -unique [concat $sites $locations]]
        puts $sysfd "region $block $region [expr {[llength $sites]+[llength $locations]-[llength $shared]}]"
    }
    foreach loc [lsort -unique $coords] {puts $sysfd "loc $block $loc"}
    if {$block eq "ps7_axi_periph"} {set fabric $cells}
    if {$block eq "bus_fixture"} {set fixture_regs $cells}
    if {$block ne "bus_fixture"} {
        lappend groups sys_$block {} $cells
        lappend groups sys_rst_$block $system_reset $cells
    }
}
if {[llength $phy]} {
    set ac [get_pins -quiet -of_objects $phy -filter {REF_PIN_NAME == CLR || REF_PIN_NAME == PRE}]
    set sync [filter $phy {ASYNC_REG == TRUE}]
    puts $sysfd "control [llength $ac] [llength $sync]"
    foreach cell $sync {puts $sysfd "sync $cell [get_property LOC $cell]"}
    if {[llength $ac]} {lappend groups gp_async $system_reset $ac}
    lappend groups gp_write $fabric $phy gp_read $phy $fabric gp_input $fixture_regs $phy gp_output $phy $fixture_regs
    if {[file tail [file dirname [pwd]]] in {gpib_safe wdserial relayce evtserial safece deadline rxstart slotce gpreset cmdflags logaddr readclear launchce launchpre ahready t1ce seqpre seqnear nrfdpre t1pack t1dup t1pair t1local t1route t1hold}} {
        # Direction and local release registers use the other edge of FCLK.
        set falling [filter $phy {NAME =~ */pads/*}]
        set rising [filter $phy {NAME !~ */pads/*}]
        if {[llength $falling]<4} {error "missing turnaround registers"}
        foreach reg $falling {puts $sysfd "turn $reg [get_property LOC $reg]"}
        if {[file tail [file dirname [pwd]]] in {gpreset cmdflags logaddr readclear launchce launchpre ahready t1ce seqpre seqnear nrfdpre t1pack t1dup t1pair t1local t1route t1hold}} {
            set stage0 [filter $falling {NAME =~ */pads/release_n_reg?0?}]
            set stage1 [filter $falling {NAME =~ */pads/release_n_reg?1?}]
            set direction [filter $falling {NAME !~ */pads/release_n_reg*}]
            if {[llength $stage0]!=1 || [llength $stage1]!=1 || [llength $direction]!=4} {
                error "missing GPIB release or direction registers"
            }
            set controls [get_pins -of_objects $direction -filter {REF_PIN_NAME == PRE || REF_PIN_NAME == CLR}]
            foreach pin $controls {
                set roots [all_fanin -flat -startpoints_only -only_cells -trace_arcs all -to $pin]
                if {[llength $roots]!=1 || [lsearch -exact $roots $stage1]<0} {
                    error "unexpected asynchronous source on $pin"
                }
                puts $sysfd "release $pin $stage1"
            }
            lappend groups gp_sync_pair $stage0 $stage1 gp_local_release $stage1 $controls \
                gp_reset_direct $system_reset $controls
        }
        lappend groups gp_to_turn $rising $falling gp_from_turn $falling $rising \
            gp_turn_fixture $falling $fixture_regs gp_reset_turn $system_reset $falling
    }
    set ps7 [get_cells -hier -filter {REF_NAME == PS7}]
    foreach pin [get_pins -of_objects $ps7 -filter {REF_PIN_NAME =~ IRQF2P*}] {
        set net [get_nets -segments -of_objects $pin]
        set drivers [get_pins -quiet -leaf -of_objects $net -filter {DIRECTION == OUT}]
        puts $sysfd "irq $pin $drivers"
    }
}
foreach mode {max min} {
    foreach {kind start stop} $groups {
        set opts [list -to $stop -delay_type $mode -max_paths 10]
        if {[llength $start]} {lappend opts -from $start}
        set paths [get_timing_paths -quiet {*}$opts]
        set name ${kind}_$mode
        puts $sysfd "paths $name [llength $paths]"
        if {[llength $paths]} {
            report_timing {*}$opts -path_type full_clock_expanded -file $name.rpt
        }
    }
}
close $sysfd
if {[file tail [file dirname [pwd]]] in {launchpre ahready t1ce seqpre seqnear nrfdpre t1pack t1dup t1pair t1local t1route t1hold}} {
    source [file join [file dirname [info script]] turn_paths.tcl]
    source [file join [file dirname [info script]] ah_paths.tcl]
}
if {[file tail [file dirname [pwd]]] in {ahready t1ce seqpre seqnear nrfdpre t1pack t1dup t1pair t1local t1route t1hold}} {
    source [file join [file dirname [info script]] filter_paths.tcl]
    source [file join [file dirname [info script]] t1_paths.tcl]
}
puts "SYSTEM_PATHS_DONE"
