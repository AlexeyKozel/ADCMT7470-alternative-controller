# C41 J7 + J6, ADRST J6.11 TXD6, ADDT J6.3 SDA1. Physical active-low lines, no inversion.
set_property PACKAGE_PIN V20 [get_ports cmdt]
set_property PACKAGE_PIN U18 [get_ports adrst]
set_property PACKAGE_PIN U20 [get_ports adtrg]
set_property PACKAGE_PIN W19 [get_ports addt]
set_property PACKAGE_PIN W18 [get_ports stdt]
set_property IOSTANDARD LVCMOS33 [get_ports {cmdt adrst adtrg addt stdt}]
set_property DRIVE 16 [get_ports {cmdt adrst adtrg}]
set_property SLEW SLOW [get_ports {cmdt adrst adtrg}]
