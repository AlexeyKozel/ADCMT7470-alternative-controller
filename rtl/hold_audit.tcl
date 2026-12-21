# Read the exact routed baseline. Only the trial branches may change a copy.
set rtl [file dirname [file normalize [info script]]]
set profile [file tail [pwd]]
open_checkpoint [file normalize ../../t1pair/margin_east_request/margin_routed.dcp]
set clk [get_clocks clk_fpga_0]
if {[llength $clk]!=1} {error "expected FCLK0"}
if {$profile ne "baseline"} {
    if {$profile ni {fix180 route180 fix220 route220}} {error "unknown hold profile"}
    set_clock_uncertainty -hold [expr {[string match *220 $profile] ? 0.220 : 0.180}] $clk
    report_timing_summary -file stress.rpt
    if {[string match fix* $profile]} {
        phys_opt_design -hold_fix
    } else {
        route_design -unroute
    }
    route_design
    report_timing_summary -file stress_after.rpt
}
set_clock_uncertainty -hold 0.100 $clk
report_timing_summary -report_unconstrained -max_paths 10 -file guarded.rpt
report_timing -delay_type min -max_paths 40000 -nworst 1 -path_type full -file endpoints.rpt
report_timing -delay_type min -max_paths 100 -nworst 1 -path_type full_clock_expanded -file bottom.rpt
report_route_status -file route.rpt
report_utilization -file utilization.rpt
report_drc -file drc.rpt
set_clock_uncertainty -hold 0.000 $clk
report_timing_summary -report_unconstrained -max_paths 10 -file timing.rpt
if {$profile ne "baseline"} {write_checkpoint -force margin_routed.dcp}
puts "HOLD_AUDIT_DONE $profile"
