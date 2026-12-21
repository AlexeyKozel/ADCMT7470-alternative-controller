# Offline only. D09 has no PL pins. The instrument profile has five.
set live [expr {$argv in {afe afe_j6}}]
if {!$live && [llength $argv]} {error "expected afe, afe_j6 or no arguments"}
set here [file dirname [file normalize [info script]]]
set rtl [file normalize [file join $here ../../rtl]]
set out [pwd]
source [file join $here ps7.tcl]
create_project s9 [file join $out project] -part xc7z010clg400-1
set_property target_language Verilog [current_project]
add_files -norecurse [concat [lsort [glob $rtl/afe_link/*.v]] [list $rtl/trigger_core.v $rtl/trigger_input.v]]
if {$live} {add_files -norecurse $here/afe_outputs.v}
update_compile_order -fileset sources_1
create_bd_design system
set ps [create_bd_cell -type ip -vlnv xilinx.com:ip:processing_system7 ps7]
s9_config $ps
if {$live} {set_property -dict [list CONFIG.PCW_USE_S_AXI_HP0 1 CONFIG.PCW_S_AXI_HP0_DATA_WIDTH 64] $ps}
apply_bd_automation -rule xilinx.com:bd_rule:processing_system7 -config {make_external "FIXED_IO, DDR" Master "Disable" Slave "Disable"} $ps
set afe [create_bd_cell -type module -reference afe_link afe]
set_property -dict [list CONFIG.RESULT_DMA $live CONFIG.CLK_HZ 50000000] $afe
apply_bd_automation -rule xilinx.com:bd_rule:axi4 -config {Clk_master {/ps7/FCLK_CLK0} Clk_slave {Auto} Clk_xbar {Auto} Master {/ps7/M_AXI_GP0} Slave {/afe/s_axi} intc_ip {New AXI Interconnect} master_apm {0}} [get_bd_intf_pins afe/s_axi]
if {$live} {
    set gpib_build 0
    source [file join $rtl afe_dma.tcl]
    set c [create_bd_cell -type ip -vlnv xilinx.com:ip:xlconstant inactive]
    set_property -dict [list CONFIG.CONST_WIDTH 1 CONFIG.CONST_VAL 0] $c
    foreach pin {safe_req ext_i line_i} {
        connect_bd_net [get_bd_pins inactive/dout] [get_bd_pins afe/$pin]
    }
    create_bd_cell -type module -reference afe_outputs pads
    connect_bd_net [get_bd_pins ps7/FCLK_CLK0] [get_bd_pins pads/clk]
    connect_bd_net [get_bd_pins rst_ps7_50M/peripheral_aresetn] [get_bd_pins pads/resetn]
    foreach pin {addt stdt} {
        connect_bd_net [create_bd_port -dir I $pin] [get_bd_pins afe/${pin}_i]
    }
    foreach {pin src} {cmdt cmdt_o adrst adrst_n_o adtrg adtrg_n_o} {
        connect_bd_net [get_bd_pins afe/$src] [get_bd_pins pads/${pin}_i]
        connect_bd_net [get_bd_pins pads/$pin] [create_bd_port -dir O $pin]
    }
} else {
    foreach {name value pins} {idle 1 {addt_i stdt_i m_axis_tready} inactive 0 {safe_req ext_i line_i}} {
        set c [create_bd_cell -type ip -vlnv xilinx.com:ip:xlconstant $name]
        set_property -dict [list CONFIG.CONST_WIDTH 1 CONFIG.CONST_VAL $value] $c
        foreach pin $pins { connect_bd_net [get_bd_pins $name/dout] [get_bd_pins afe/$pin] }
    }
    connect_bd_net [get_bd_pins rst_ps7_50M/peripheral_aresetn] [get_bd_pins afe/dma_resetn]
    connect_bd_net [get_bd_pins afe/irq] [get_bd_pins ps7/IRQ_F2P]
}
set seg [get_bd_addr_segs -of_objects [get_bd_addr_spaces ps7/Data] -filter {NAME =~ "*afe*"}]
if {[llength $seg]!=1} {error "bad GP0 map"}
set_property offset 0x43C00000 $seg
set_property range 4K $seg
validate_bd_design
save_bd_design
if {[llength [get_bd_intf_ports]] != 2 || ![llength [get_bd_intf_ports DDR]] || ![llength [get_bd_intf_ports FIXED_IO]]} {error "unexpected package interface: [get_bd_intf_ports]"}
report_property -all $ps -file ps7.rpt
set bd [get_files system.bd]
set_property synth_checkpoint_mode None $bd
generate_target all $bd
add_files -norecurse [make_wrapper -files $bd -top]
set_property top system_wrapper [current_fileset]
if {$live} {
    set pins [expr {$argv eq "afe_j6" ? "afe_pins_j6.xdc" : "afe_pins.xdc"}]
    puts "S9_PINOUT $pins"
    add_files -fileset constrs_1 -norecurse [list $here/$pins $here/afe_async.xdc]
    set_property USED_IN_SYNTHESIS false [get_files afe_async.xdc]
}
add_files -fileset constrs_1 -norecurse $here/guard.xdc
set_property PROCESSING_ORDER LATE [get_files guard.xdc]
set_property USED_IN_SYNTHESIS false [get_files guard.xdc]
update_compile_order -fileset sources_1
launch_runs synth_1 -jobs 2
wait_on_run synth_1
if {[get_property PROGRESS [get_runs synth_1]] ne "100%"} {error "synthesis failed"}
launch_runs impl_1 -to_step write_bitstream -jobs 2
wait_on_run impl_1
if {[get_property PROGRESS [get_runs impl_1]] ne "100%"} {error "implementation failed"}
open_run impl_1
if {$live} {source [file join $here afe_reports.tcl]} else {source [file join $here reports.tcl]}
