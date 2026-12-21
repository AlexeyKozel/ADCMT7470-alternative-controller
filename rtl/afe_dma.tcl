# Included after GP0 automation by afe_ps.tcl. Single synchronous domain.
set_property CONFIG.NUM_MI [expr {$gpib_build ? 3 : 2}] [get_bd_cells ps7_axi_periph]
set d [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_dma:7.1 axi_dma]
set cfg [list CONFIG.c_include_sg 0 CONFIG.c_sg_length_width 16 CONFIG.c_micro_dma 0 \
    CONFIG.c_include_mm2s 0 CONFIG.c_include_s2mm 1 CONFIG.c_addr_width 32 \
    CONFIG.c_m_axi_s2mm_data_width 64 CONFIG.c_s_axis_s2mm_tdata_width 64 \
    CONFIG.c_s2mm_burst_size 16 \
    CONFIG.c_include_s2mm_dre 0 CONFIG.c_sg_include_stscntrl_strm 0]
set_property -dict $cfg $d
set hp [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_interconnect:2.1 dma_hp]
set_property -dict [list CONFIG.NUM_MI 1 CONFIG.NUM_SI 1] $hp
foreach {a b} {ps7_axi_periph/M01_AXI axi_dma/S_AXI_LITE afe/m_axis axi_dma/S_AXIS_S2MM
               axi_dma/M_AXI_S2MM dma_hp/S00_AXI dma_hp/M00_AXI ps7/S_AXI_HP0} {
    connect_bd_intf_net [get_bd_intf_pins $a] [get_bd_intf_pins $b]
}
foreach pin {ps7_axi_periph/M01_ACLK axi_dma/s_axi_lite_aclk axi_dma/m_axi_s2mm_aclk
             dma_hp/ACLK dma_hp/S00_ACLK dma_hp/M00_ACLK ps7/S_AXI_HP0_ACLK} {
    connect_bd_net [get_bd_pins ps7/FCLK_CLK0] [get_bd_pins $pin]
}
foreach pin {ps7_axi_periph/M01_ARESETN axi_dma/axi_resetn dma_hp/S00_ARESETN dma_hp/M00_ARESETN} {
    connect_bd_net [get_bd_pins rst_ps7_50M/peripheral_aresetn] [get_bd_pins $pin]
}
connect_bd_net [get_bd_pins rst_ps7_50M/interconnect_aresetn] [get_bd_pins dma_hp/ARESETN]
connect_bd_net [get_bd_pins axi_dma/s2mm_prmry_reset_out_n] [get_bd_pins afe/dma_resetn]
set irq [create_bd_cell -type ip -vlnv xilinx.com:ip:xlconcat:2.1 fabric_irqs]
set_property CONFIG.NUM_PORTS [expr {$gpib_build ? 3 : 2}] $irq
foreach {a b} {afe/irq fabric_irqs/In0 axi_dma/s2mm_introut fabric_irqs/In1 fabric_irqs/dout ps7/IRQ_F2P} {
    connect_bd_net [get_bd_pins $a] [get_bd_pins $b]
}
assign_bd_address -offset 0x40400000 -range 64K -target_address_space [get_bd_addr_spaces ps7/Data] [get_bd_addr_segs -of_objects [get_bd_intf_pins axi_dma/S_AXI_LITE]]
set ddr [lsearch -inline -glob [get_bd_addr_segs -of_objects [get_bd_intf_pins ps7/S_AXI_HP0]] *DDR_LOWOCM]
if {$ddr eq ""} {error "HP0 DDR missing"}
assign_bd_address -force -offset 0 -range 256M -target_address_space [get_bd_addr_spaces -of_objects [get_bd_intf_pins axi_dma/M_AXI_S2MM]] $ddr
