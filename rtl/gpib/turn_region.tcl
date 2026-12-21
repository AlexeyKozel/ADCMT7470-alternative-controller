# Keep the half-cycle direction and handshake paths local. No fixed BELs.
set gp [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */gpib/inst/core/*}]
set turn [filter $gp {NAME =~ */pads/history_reg* || NAME =~ */pads/te_reg}]
set handshake [filter $gp {NAME =~ */core/sh_reg* || NAME =~ */core/FSM_sequential_ah_reg* || NAME =~ */core/ah_reg*}]
set payload [filter $gp {NAME =~ */core/src_byte_reg* || NAME =~ */core/src_eoi_reg || NAME =~ */core/src_poll_reg}]
set delayregs [filter $gp {NAME =~ */core/t1_reg*}]
if {[llength $turn]!=4 || [llength $handshake]!=6 || [llength $payload]!=10 || [llength $delayregs]!=16} {
    error "unexpected GPIB register inventory: $turn $handshake $payload $delayregs"
}
set region [create_pblock gpib_turn]
set_property IS_SOFT FALSE $region
if {[file tail [pwd]] in {margin_east_bus margin_east_cluster margin_east_filters margin_east_request}} {
    resize_pblock $region -add SLICE_X20Y39:SLICE_X25Y46
} else {
    resize_pblock $region -add SLICE_X22Y44:SLICE_X25Y49
}
add_cells_to_pblock $region [concat $turn $handshake $payload $delayregs]
if {[file tail [pwd]] in {margin_east_local margin_east_cluster margin_east_filters margin_east_request}} {
    # Keep both the TX and listener logic with the registers.
    set outputs [get_pins -of_objects $turn -filter {REF_PIN_NAME == Q}]
    set cone [filter [all_fanout -flat -only_cells -from $outputs] {REF_NAME =~ LUT* && NAME =~ */gpib/inst/core/*}]
    if {[llength $cone]<3} {error "missing half-cycle LUTs"}
    add_cells_to_pblock $region $cone
    puts "TURN_LUTS [llength $cone] $cone"
}
puts "TURN_GROUP $turn $handshake $payload $delayregs"
# Extend Cluster to the *outputs* of the existing filters. Leave the input
# synchronizers, filter counters and the separate release Pblock alone.
if {[file tail [pwd]] in {margin_east_filters margin_east_request}} {
    set filtered [filter $gp {NAME =~ */core/f_ifc/q_reg || NAME =~ */core/f_atn/q_reg}]
    if {[llength $filtered]!=2} {error "missing IFC/ATN filter outputs"}
    add_cells_to_pblock $region $filtered
    if {[file tail [pwd]] eq "margin_east_request"} {
        set te_d [get_pins -of_objects [filter $turn {NAME =~ */pads/te_reg}] -filter {REF_PIN_NAME == D}]
        set fanin [all_fanin -flat -only_cells -to $te_d]
        set request [filter $fanin {REF_NAME =~ LUT*}]
        if {[llength $request]!=1} {error "unexpected TE request logic: $request"}
        add_cells_to_pblock $region $request
        puts "TURN_REQUEST $request"
    }
}
