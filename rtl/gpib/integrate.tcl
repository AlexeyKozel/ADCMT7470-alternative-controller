# GP0 M02, 4 KiB. Preserve the AFE and S2MM address/IRQ assignments.
create_bd_cell -type module -reference gpib_axi gpib
create_bd_cell -type module -reference gpib_fixture bus_fixture
connect_bd_intf_net [get_bd_intf_pins ps7_axi_periph/M02_AXI] [get_bd_intf_pins gpib/s_axi]
foreach pin {ps7_axi_periph/M02_ACLK gpib/s_axi_aclk bus_fixture/clk} {
    connect_bd_net [get_bd_pins ps7/FCLK_CLK0] [get_bd_pins $pin]
}
foreach pin {ps7_axi_periph/M02_ARESETN gpib/s_axi_aresetn bus_fixture/resetn} {
    connect_bd_net [get_bd_pins rst_ps7_50M/peripheral_aresetn] [get_bd_pins $pin]
}
connect_bd_net [get_bd_pins gpib/irq] [get_bd_pins fabric_irqs/In2]
foreach pin {dio_n_i dio_n_o atn_n ifc_n ren_n eoi_n_i eoi_n_o dav_n_i dav_n_o
             nrfd_n_i nrfd_n_o ndac_n_i ndac_n_o srq_n oe_tx oe_hs oe_eoi te pe dc sc rem_o srq_o get_o} {
    connect_bd_net [get_bd_pins gpib/$pin] [get_bd_pins bus_fixture/$pin]
}
assign_bd_address -offset 0x43C10000 -range 4K -target_address_space [get_bd_addr_spaces ps7/Data] [get_bd_addr_segs -of_objects [get_bd_intf_pins gpib/s_axi]]
