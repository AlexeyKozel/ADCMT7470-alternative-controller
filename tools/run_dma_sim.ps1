param([string]$Bin='D:\AMDDesignTools\2026.1\Vivado\bin',
      [ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$S9)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$bd="$root/build/afe_v2/dma/project/measure.gen/sources_1/bd/system"
$out="$root/build/afe_v2/dma_sim"
if ($S9) {
    $bd="$root/build/$S9/project/s9.gen/sources_1/bd/system"
    $out="$root/build/$S9/dma_sim"
}
New-Item -ItemType Directory -Force $out | Out-Null
Push-Location $out
try {
    & "$Bin/xvlog.bat" "$Bin/../data/verilog/src/glbl.v"
    if ($LASTEXITCODE) {throw "glbl"}
    foreach ($test in 'banks','ip') {
        $opts=@()
        if ($test -eq 'ip') {
            & "$Bin/xvhdl.bat" -work work "$bd/ip/system_axi_dma_0/sim/system_axi_dma_0.vhd"
            if ($LASTEXITCODE) {throw 'DMA wrapper'}
            $opts=@('-d','DMA_IP')
            if ($S9) {
                $ip = @(Get-ChildItem "$bd/ipshared" -Recurse -Filter '*.v' |
                    Where-Object { $_.Name -match '^(axi_infrastructure|axi_register_slice|axi_protocol_converter|generic_baseblocks|axi_data_fifo|fifo_generator)' } |
                    Sort-Object Name | ForEach-Object { $_.FullName })
                $headers = @(Get-ChildItem "$bd/ipshared" -Recurse -Filter 'axi_infrastructure*.vh')
                if ($headers.Count -ne 1) {throw 'Expected AXI header'}
                & "$Bin/xvlog.bat" -i $headers[0].DirectoryName @ip "$bd/ip/system_dma_hp_imp_auto_pc_0/sim/system_dma_hp_imp_auto_pc_0.v" "$bd/sim/system.v"
                if ($LASTEXITCODE) {throw 'HP0 converter'}
                $opts+=@('-d','S9_HP')
            }
        }
        & "$Bin/xvlog.bat" -sv @opts "$root/rtl/afe_link/result_banks.v" "$root/rtl/tb_result_dma.sv"
        if ($LASTEXITCODE) {throw 'testbench'}
        & "$Bin/xelab.bat" tb_result_dma glbl -L work -L xpm -L unisims_ver -s $test -timescale 1ns/1ps
        if ($LASTEXITCODE) {throw 'elaboration'}
        & "$Bin/xsim.bat" $test -R -log "$test.log"
        if ($LASTEXITCODE -or !(Select-String -Quiet -Path "$test.log" -Pattern '^RESULT PASS') -or
            (Select-String -Quiet -Path "$test.log" -Pattern '^Fatal:|^ERROR:')) {throw $test}
    }
    if ($S9 -and !(Select-String -Quiet -Path ip.log -Pattern '^HP0 PASS')) {throw 'Missing HP0 test'}
} finally {Pop-Location}
