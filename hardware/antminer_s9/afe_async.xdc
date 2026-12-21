# Asynchronous interface. Conservative on-chip propagation budgets only.
set_max_delay -datapath_only 12.000 -from [get_ports {addt stdt}] -to [get_pins -hier -filter {NAME =~ */u_addt/s1_reg/D || NAME =~ */u_stdt/s1_reg/D}]
set_max_delay -datapath_only 12.000 -from [get_pins {system_i/pads/inst/released_reg/C system_i/afe/inst/u_core/u_tx/line_reg/C system_i/afe/inst/u_core/adrst_n_o_reg/C system_i/afe/inst/u_core/adtrg_n_o_reg/C}] -to [get_ports {cmdt adrst adtrg}]
