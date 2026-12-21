# XSDB. Called only by boot_ram.py after offline checks. Cold JTAG boot only.
# Based on 7470_ctrl_claude boot_linux.tcl and C41 cold_pl_boot.tcl.
proc s9_one {matches label} {
    if {[llength $matches] != 1} { error "Expected exactly one $label" }
    return [lindex $matches 0]
}

proc s9_select {serial} {
    if {![regexp {^[A-Za-z0-9_-]+$} $serial]} {error "Invalid cable serial"}
    set filter [format {level == 1 && jtag_cable_serial == "%s"} $serial]
    set taps [jtag targets -target-properties -timeout 8 -filter $filter]
    if {[llength $taps] != 2} {error "Expected two TAPs on $serial"}
    set dap {}; set pl {}
    foreach tap $taps {
        if {[scan [dict get $tap idcode] %x id] != 1} {error "Invalid IDCODE"}
        set ir [dict get $tap irlen]
        if {$ir==4 && $id==0x4ba00477} {set dap [dict get $tap target_ctx]}
        if {$ir==6 && ($id & 0x0fffffff)==0x03722093} {set pl [dict get $tap target_ctx]}
    }
    if {$dap eq "" || $pl eq ""} {error "Expected ARM DAP and XC7Z010"}
    set nodes [targets -target-properties]
    set cpus {}; set fabrics {}; set parents {}
    foreach node $nodes {
        if {![dict exists $node jtag_device_ctx]} continue
        set ctx [dict get $node jtag_device_ctx]
        set name [dict get $node name]
        if {$ctx eq $dap && [string match -nocase {*Cortex-A9*#0} $name]} {lappend cpus $node}
        if {$ctx eq $pl && $name eq "xc7z010"} {lappend fabrics [dict get $node target_id]}
    }
    set cpu [s9_one $cpus CPU0]
    foreach node $nodes {
        if {[dict get $node name] eq "APU" && [dict get $node target_ctx] eq [dict get $cpu parent_ctx]} {
            lappend parents [dict get $node target_id]
        }
    }
    return [list [s9_one $parents APU] [dict get $cpu target_id] [s9_one $fabrics PL]]
}

proc s9_read {addr} {
    return [expr {[mrd -force -value $addr] & 0xffffffff}]
}

proc s9_expect {label addr mask expected} {
    set value [s9_read $addr]
    if {($value & $mask) != $expected} {
        error [format "%s @%08X got %08X mask %08X expected %08X" $label $addr $value $mask $expected]
    }
}

proc s9_identity {} {
    s9_expect BOOT_MODE 0xF800025C 15 0
    s9_expect PSS_IDCODE 0xF8000530 0x0fffffff 0x03722093
}

proc s9_ps {} {
    s9_identity
    s9_expect PLL_LOCK 0xF800010C 7 7
    s9_expect ARM_PLL 0xF8000100 0x7f013 0x28000
    s9_expect DDR_PLL 0xF8000104 0x7f013 0x20000
    s9_expect IO_PLL 0xF8000108 0x7f013 0x1e000
    s9_expect ARM_CLK 0xF8000120 0x1f003f30 0x1f000200
    s9_expect DDR_CLK 0xF8000124 0xfff00003 0x0c200003
    s9_expect FCLK0 0xF8000170 0x03f03f30 0x00400500
    s9_expect DDRC_X16 0xF8006000 0x1ffff 0x85
    s9_expect DDR_MODE 0xF8006054 7 1
    puts "PS7 PLL locked, DDR x16 normal, FCLK0 IO_PLL /5 /4"
}

proc s9_memory {} {
    # Destructive, before downloads only. Exercise both halves of each AXI word.
    for {set bit 0} {$bit<32} {incr bit} {
        foreach inv {0 0xffffffff} {
            set pattern [expr {(1 << $bit) ^ $inv}]
            mwr -force 0x00100000 $pattern
            s9_expect DQ 0x00100000 0xffffffff $pattern
        }
    }
    set base 0x05555554
    set locations [list $base 0x00100000 0x02000000 0x02080000 0x04000000 0x0ffffffc]
    for {set bit 2} {$bit<28} {incr bit} {
        lappend locations [expr {$base ^ (1 << $bit)}]
    }
    foreach seed {0x5a5a5a5a 0xa5a5a5a5} {
        foreach addr $locations {mwr -force $addr [expr {$seed ^ $addr}]}
        foreach addr $locations {s9_expect DDR_ALIAS $addr 0xffffffff [expr {$seed ^ $addr}]}
    }
    puts "DDR sparse check passed"
}

proc s9_fabric {s9d} {
    s9_ps
    s9_expect FPGA_RST 0xf8000240 15 0
    s9_expect LEVEL_SHIFTERS 0xf8000900 15 15
    s9_expect AFE_ID 0x43c00000 0xffffffff 0x41464c02
    s9_expect ABI 0x43c00004 0xffffffff 0x00020004
    s9_expect GP0_CAP 0x43c00090 0xffffffff 0x47503001
    s9_expect HZ 0x43c0001c 0xffffffff 50000000
    foreach {label offset} {CTRL 8 STATUS 12 FAULT 16 LEVELS 24 WD_STATUS 124 LOG_LEVEL 328} {
        s9_expect $label [expr {0x43c00000+$offset}] 0xffffffff 0
    }
    if {$s9d} {
        s9_expect DMA_CAP 0x43c000a0 0xffffffff 0x44530101
        s9_expect DMA_BANKS 0x43c00098 0xffffffff 0
        s9_expect SEQ_CTRL 0x43c00080 0xffffffff 0
        s9_expect DMA_RECEIPT 0x43c0009c 0xffffffff 0
    }
    # Bracket both JTAG reads. Use modulo subtraction across a TIME_LO wrap.
    set a [clock milliseconds]
    set t [s9_read 0x43c00030]
    set b [clock milliseconds]
    after 500
    set c [clock milliseconds]
    set delta [expr {([s9_read 0x43c00030]-$t) & 0xffffffff}]
    set d [clock milliseconds]
    if {$b<$a || $c-$b<450 || $d<$c || $b-$a>50 || $d-$c>50 || $d-$a>2000} {
        error "Unreliable JTAG clock interval"
    }
    if {!$delta} {error "TIME stopped"}
    if {$delta<49000*($c-$b) || $delta>51000*($d-$a)} {error "TIME rate inconsistent with FCLK0"}
    puts "GP0 alive, AFE disabled, TIME delta=$delta in [expr {$c-$b}]..[expr {$d-$a}] ms"
}

proc s9_boot {dir serial stage} {
    set s9d [file exists [file join $dir s9_afe.bit]]
    if {$s9d && [file exists [file join $dir s9_gp0.bit]]} {error "Mixed PL profiles"}
    if {$stage ni {check linux} && $stage ne [expr {$s9d ? "serve" : "probe"}]} {error "Unknown stage"}
    connect -url 127.0.0.1:3121
    try {
        after 1000
        lassign [s9_select $serial] apu cpu fabric
        targets $apu
        s9_identity
        targets $fabric
        if {[fpga -state] ne "FPGA is not configured"} {error "Cold start with empty PL required"}
        targets $apu
        rst -system
        after 1000
        lassign [s9_select $serial] apu cpu fabric
        targets $apu
        s9_identity
        uplevel #0 [list source [file join $dir ps7_init.tcl]]
        # Generated poll only prints a warning on timeout.
        proc ::mask_poll {addr mask} {
            set deadline [expr {[clock milliseconds]+10000}]
            while {([s9_read $addr] & $mask)==0} {
                if {[clock milliseconds]>=$deadline} {error "PS7 timeout $addr mask $mask"}
                after 1
            }
        }
        ps7_init
        s9_ps
        s9_expect RESET_HELD 0xf8000240 1 1
        targets $fabric
        fpga -file [file join $dir [expr {$s9d ? "s9_afe.bit" : "s9_gp0.bit"}]]
        if {[fpga -state] ne "FPGA is configured"} {error "PL configuration failed"}
        lassign [s9_select $serial] apu cpu fabric
        targets $apu
        s9_expect RESET_HELD 0xf8000240 1 1
        ps7_post_config
        after 50
        targets $cpu
        rst -processor
        if {![string match {Stopped*} [state]]} {error "CPU0 not stopped"}
        set s [rrd -no-bits cp15 1 sctlr]
        if {![regexp -nocase {^\s*\S+:\s+(?:0x)?([0-9a-f]+)\s*$} $s -> hex] ||
            [scan $hex %x ctl]!=1 || ($ctl & 0x1005)} {error "CPU0 MMU/cache state: $s"}
        s9_memory
        s9_fabric $s9d
        if {$stage eq "check"} {puts "S9_CHECK_PASS CPU0 stopped"; return}
        set base [expr {$s9d ? "antminer-dma" : "antminer-afe"}]
        set dtb [file join $dir $base[expr {$stage eq "linux" ? "" : "-ready"}].dtb]
        set kernel [file join $dir zImage]
        set elf [file join $dir u-boot.elf]
        dow -data $dtb 0x02000000
        dow -data $kernel 0x02080000
        dow $elf
        verify -data $dtb 0x02000000
        verify -data $kernel 0x02080000
        verify $elf
        s9_fabric $s9d
        if {![string match {Stopped*} [state]]} {error "CPU0 not stopped before handoff"}
        con
        puts "S9_HANDOFF $stage CPU0 resumed; confirm Linux via UART1 115200"
    } finally {
        disconnect
    }
}

if {[llength $argv]!=3 || [lindex $argv 0] ne "--ram"} {error "Use boot_ram.py"}
s9_boot [file dirname [file normalize [info script]]] {*}[lrange $argv 1 end]
