foreach port [get_ports] {
    if {![regexp {^(DDR_|FIXED_IO_)} $port]} {error "unexpected PL port $port"}
}
set clk [get_clocks clk_fpga_0]
if {[llength $clk]!=1 || abs([get_property PERIOD $clk]-20.0)>0.001} {error "bad clock"}
report_timing_summary -report_unconstrained -max_paths 10 -file stress.rpt
set_clock_uncertainty -hold 0.100 $clk
report_timing_summary -report_unconstrained -max_paths 10 -file guarded.rpt
report_timing -delay_type min -max_paths 40000 -nworst 1 -path_type full -file endpoints.rpt
set_clock_uncertainty -hold 0.000 $clk
report_timing_summary -report_unconstrained -max_paths 10 -file timing.rpt
report_route_status -file route.rpt
report_drc -file drc.rpt
report_utilization -file utilization.rpt
file copy -force [lindex [glob [file join $out project s9.runs impl_1 *.bit]] 0] [file join $out s9_gp0.bit]
write_cfgmem -force -format bin -interface SMAPx32 -disablebitswap -loadbit "up 0x0 [file join $out s9_gp0.bit]" [file join $out s9_gp0.bin]
write_hw_platform -fixed -include_bit -force -file [file join $out system.xsa]
puts "S9_DONE"
