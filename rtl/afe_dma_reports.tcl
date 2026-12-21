set ps [get_cells -hier -filter {REF_NAME == PS7}]
set hp_pins [get_pins -of_objects $ps -filter {REF_PIN_NAME =~ SAXIHP0* && REF_PIN_NAME != SAXIHP0ACLK}]
set mem [get_cells -hier -filter {REF_NAME =~ RAMB* && NAME =~ */afe/*banks*}]
set local_regs [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */afe/*}]
set dma_regs [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */axi_dma/*}]
set banks [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */afe/*banks*}]
puts "DMA_PATHS HP=[llength $hp_pins] RAM=$mem DMA=[llength $dma_regs] banks=[llength $banks]"
foreach mode {min max} {
    foreach {kind objects} [list local $local_regs bank $banks dma $dma_regs ram $mem] {
        if {[llength $objects]} {
            report_timing -to $objects -delay_type $mode -max_paths 10 -file ${kind}_${mode}.rpt
        }
    }
    foreach dir {IN OUT} {
        set pins [filter $hp_pins "DIRECTION == $dir"]
        if {[llength $pins]} {
            if {$dir eq "IN"} {
                report_timing -to $pins -delay_type $mode -max_paths 10 -file hp_${dir}_${mode}.rpt
            } else {
                report_timing -from $pins -delay_type $mode -max_paths 10 -file hp_${dir}_${mode}.rpt
            }
        }
    }
    if {[llength $banks] && [llength $dma_regs]} {
        report_timing -from $banks -to $dma_regs -delay_type $mode -max_paths 10 -file stream_${mode}.rpt
        report_timing -from $dma_regs -to $banks -delay_type $mode -max_paths 10 -file ready_${mode}.rpt
    }
    if {[llength $mem]} {
        report_timing -from $mem -delay_type $mode -max_paths 10 -file ram_out_${mode}.rpt
    }
    report_timing -delay_type $mode -max_paths 40 -path_type full_clock_expanded -file expanded_${mode}.rpt
}
