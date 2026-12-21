# East + Request, after opt_design. No timing exceptions or extra cycles.
proc t1_distribution {variant turn regs} {
    foreach cell $regs {
        if {![regexp {t1_reg\[([0-9]+)\]$} $cell -> bit]} {error "unexpected register $cell"}
        set ff($bit) $cell
    }
    if {$variant in {t1dup t1pair t1local}} {
        set ce [get_pins -of_objects $regs -filter {REF_PIN_NAME == CE}]
        set old [get_nets -of_objects $ce]
        set src [get_cells -of_objects [get_pins -leaf -of_objects $old -filter {DIRECTION == OUT}]]
        if {[llength $ce]!=16 || [llength $old]!=1 || [llength $src]!=1 ||
                [get_property REF_NAME $src] ne "LUT3"} {error "unexpected T1 CE $old $src"}
        set core [file dirname $ff(0)]
        set copy [create_cell -reference LUT3 $core/t1_ce_upper]
        set_property INIT [get_property INIT $src] $copy
        foreach pin {I0 I1 I2} {
            set input [get_nets -of_objects [get_pins $src/$pin]]
            connect_net -hierarchical -net $input -objects [get_pins $copy/$pin]
        }
        set upper [create_net $core/t1_ce_hi]
        connect_net -net $upper -objects [get_pins $copy/O]
        for {set i 8} {$i < 16} {incr i} {
            set sink [get_pins $ff($i)/CE]
            disconnect_net -net $old -objects $sink
            connect_net -net $upper -objects $sink
        }
        add_cells_to_pblock [get_pblocks gpib_turn] $copy
        if {$variant eq "t1local"} {
            set_property LOC SLICE_X22Y42 $src
            set_property LOC SLICE_X22Y44 $copy
        }
        puts "T1_CE_SPLIT $src $copy [get_property INIT $copy]"
    }
    if {$variant in {t1pack t1pair t1local}} {
        # Four clock-compatible FDCE per slice. Leave BEL and pin choice free.
        set_property LOC SLICE_X23Y45 $turn
        for {set i 0} {$i < 16} {incr i} {
            set_property LOC SLICE_X23Y[expr {41+$i/4}] $ff($i)
        }
    }
}
t1_distribution $variant $turn $delayregs
