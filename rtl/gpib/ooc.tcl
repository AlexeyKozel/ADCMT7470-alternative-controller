# Internal paths only. No pads, board delays or bitstream.
read_verilog [lindex $argv 0]
synth_design -top z_gpib -part xc7z010clg400-1 -mode out_of_context
create_clock -name clk -period 20 [get_ports clk]
opt_design
place_design
route_design
report_utilization -file utilization.rpt
report_route_status -file route.rpt
report_timing_summary -report_unconstrained -file timing.rpt
check_timing -verbose -file coverage.rpt
report_drc -file drc.rpt
set setup [get_property SLACK [get_timing_paths -setup -max_paths 1]]
set hold [get_property SLACK [get_timing_paths -hold -max_paths 1]]
puts "GPIB_OOC setup_ns=$setup hold_ns=$hold"
if {$setup < 0 || $hold < 0} { error "internal timing failed" }
