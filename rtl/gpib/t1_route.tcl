# Change only the direction-to-CE nets on the routed Request checkpoint.
set gp [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */gpib/inst/core/*}]
set turn [filter $gp {NAME =~ */pads/history_reg* || NAME =~ */pads/te_reg}]
set regs [filter $gp {NAME =~ */core/t1_reg*}]
set ce [get_nets -of_objects [get_pins -of_objects $regs -filter {REF_PIN_NAME == CE}]]
set lut [get_cells -of_objects [get_pins -leaf -of_objects $ce -filter {DIRECTION == OUT}]]
set permit [get_nets -of_objects [get_pins -of_objects $lut -filter {REF_PIN_NAME == I1}]]
set orig [get_pins -leaf -of_objects $permit -filter {DIRECTION == OUT}]
if {[llength $turn]!=4 || [llength $regs]!=16 || [llength $ce]!=1 ||
        ![string match */pads/oe_tx_INST_0/O $orig]} {error "unexpected CE cone: $lut $orig"}
set outputs [get_nets -of_objects [get_pins -of_objects $turn -filter {REF_PIN_NAME == Q}]]
set nets [concat $outputs $permit $ce]
puts "T1_ROUTE $nets"
route_design -unroute -nets $nets
route_design -delay -nets $nets
