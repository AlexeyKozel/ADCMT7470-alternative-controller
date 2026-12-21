# Run on routed system_wrapper. Do not feed instrument bitstreams to the D09 loader.
set clk [get_clocks clk_fpga_0]
if {[llength $clk]!=1 || abs([get_property PERIOD $clk]-20.0)>0.001} {error "bad clock"}
set portlist {}
foreach port [get_ports] {
    if {![regexp {^(DDR_|FIXED_IO_)} $port]} {lappend portlist [get_property NAME $port]}
}
if {[lsort $portlist] ne "addt adrst adtrg cmdt stdt"} {error "unexpected PL pins $portlist"}
report_timing_summary -report_unconstrained -max_paths 10 -file stress.rpt
set_clock_uncertainty -hold 0.100 $clk
report_timing_summary -report_unconstrained -max_paths 20 -file guarded.rpt
report_timing -delay_type min -max_paths 40000 -nworst 1 -path_type full -file endpoints.rpt
report_timing -delay_type max -max_paths 30 -path_type full_clock_expanded -file setup.rpt
report_io -file pins.rpt
report_high_fanout_nets -max_nets 40 -file fanout.rpt
report_clock_interaction -file interaction.rpt
report_clocks -file clocks.rpt
report_cdc -file cdc.rpt
report_exceptions -file exceptions.rpt
check_timing -verbose -file coverage.rpt
report_utilization -hierarchical -file hierarchy.rpt
set fd [open pins.txt w]
foreach name {addt stdt cmdt adrst adtrg} {
    set port [get_ports $name]
    puts $fd "$name [get_property PACKAGE_PIN $port] [get_property DIRECTION $port] [get_property IOSTANDARD $port] [get_property DRIVE $port] [get_property SLEW $port]"
    if {$name in {addt stdt}} {
        report_timing -from $port -delay_type max -max_paths 5 -file ${name}.rpt
        foreach i {1 2} {
            set ff($i) [get_cells -hier -filter "NAME =~ */u_${name}/s${i}_reg"]
            if {[llength $ff($i)]!=1 || ![get_property ASYNC_REG $ff($i)]} {error "missing synchronizer $name $i"}
            puts $fd "$name $i $ff($i) [get_property LOC $ff($i)] [get_property BEL $ff($i)]"
        }
        foreach mode {min max} {
            report_timing -from $ff(1) -to $ff(2) -delay_type $mode -file ${name}_sync_${mode}.rpt
        }
    } else {
        report_timing -to $port -max_paths 5 -nworst 5 -delay_type max -file ${name}.rpt
    }
}
close $fd
source [file join $rtl afe_dma_reports.tcl]
set gp [get_pins -of_objects $ps -filter {REF_PIN_NAME =~ MAXIGP0* && REF_PIN_NAME != MAXIGP0ACLK}]
foreach mode {min max} {
    report_timing -from [filter $gp {DIRECTION == OUT}] -delay_type $mode -max_paths 10 -file gp_OUT_${mode}.rpt
    report_timing -to [filter $gp {DIRECTION == IN}] -delay_type $mode -max_paths 10 -file gp_IN_${mode}.rpt
}
set fg [open init.txt w]
foreach cell [get_cells -hier -filter {NAME =~ */pads/* && IS_SEQUENTIAL}] {
    puts $fg "$cell [get_property REF_NAME $cell] [get_property INIT $cell]"
}
close $fg
report_methodology -file methodology.rpt
set_clock_uncertainty -hold 0.000 $clk
report_timing_summary -report_unconstrained -max_paths 10 -file timing.rpt
report_route_status -file route.rpt
report_drc -file drc.rpt
report_utilization -file utilization.rpt
file copy -force [lindex [glob [file join $out project s9.runs impl_1 *.bit]] 0] [file join $out s9_afe.bit]
write_cfgmem -force -format bin -interface SMAPx32 -disablebitswap -loadbit "up 0x0 [file join $out s9_afe.bit]" [file join $out s9_afe.bin]
write_hw_platform -fixed -include_bit -force -file [file join $out system.xsa]
puts "S9_DONE"
