# Group only the reset launch FF, common inverter and falling-edge pair.
set launch [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */rst_ps7_50M/U0/ACTIVE_LOW_PR_OUT_DFF*.FDRE_PER_N}]
set pair [get_cells -hier -filter {ASYNC_REG == TRUE && NAME =~ */gpib/inst/core/pads/release_n_reg*}]
set clear [get_pins -of_objects $pair -filter {REF_PIN_NAME == CLR}]
set inv [get_cells -of_objects [get_pins -leaf -of_objects [get_nets -of_objects $clear] -filter {DIRECTION == OUT}] -filter {REF_NAME == LUT1}]
if {[llength $launch]!=1 || [llength $pair]!=2 || [llength $clear]!=2 || [llength $inv]!=1} {
    error "unexpected GPIB reset topology"
}
set region [create_pblock gpib_release]
set_property IS_SOFT FALSE $region
if {[file tail [pwd]] in {margin_central margin_central_explore}} {
    resize_pblock $region -add SLICE_X24Y46:SLICE_X31Y53
} else {
    resize_pblock $region -add SLICE_X30Y46:SLICE_X37Y53
}
add_cells_to_pblock $region [concat $launch $inv $pair]
puts "RELEASE_GROUP $launch $inv $pair"
