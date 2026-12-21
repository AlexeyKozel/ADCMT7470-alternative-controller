param([switch]$Gpib, [switch]$GpibSafe, [switch]$WdSerial, [switch]$RelayCE, [switch]$EvtSerial, [switch]$SafeCE, [switch]$Deadline, [switch]$RxStart, [switch]$Slots, [switch]$GpReset, [switch]$CmdFlags, [switch]$LogAddr, [switch]$DebugSignals, [string]$Bin='D:\AMDDesignTools\2026.1\Vivado\bin',
      [ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$S9)
$ErrorActionPreference='Stop'
$root = Split-Path -Parent $PSScriptRoot
$rtl = Join-Path $root 'rtl'
if ($LogAddr -or $CmdFlags -or $GpReset -or $Slots -or $RxStart -or $Deadline -or $SafeCE -or $EvtSerial -or $RelayCE -or $WdSerial -or $GpibSafe) { $Gpib=$true }
$variant=if ($LogAddr) {'logaddr'} elseif ($CmdFlags) {'cmdflags'} elseif ($GpReset) {'gpreset'} elseif ($Slots) {'slotce'} elseif ($RxStart) {'rxstart'} elseif ($Deadline) {'deadline'} elseif ($SafeCE) {'safece'} elseif ($EvtSerial) {'evtserial'} elseif ($RelayCE) {'relayce'} elseif ($WdSerial) {'wdserial'} elseif ($GpibSafe) {'gpib_safe'} elseif ($Gpib) {'gpib'} else {'ps7'}
$bd = Join-Path $root "build/afe_v2/$variant/project/measure.gen/sources_1/bd/system"
$out = Join-Path $root 'build/afe_v2/gp0'
if ($Gpib) { $out += '-'+$variant }
if ($S9) {
    if ($Gpib) {throw 'Separate S9 profile'}
    $bd="$root/build/$S9/project/s9.gen/sources_1/bd/system"
    $out="$root/build/$S9/gp0_sim"
}
$visibility=@()
if ($DebugSignals) { $out += '-debug'; $visibility=@('-debug','typical') }
New-Item -ItemType Directory -Force $out | Out-Null
$converter = "$bd/ip/system_ps7_axi_periph_imp_auto_pc_0/sim/system_ps7_axi_periph_imp_auto_pc_0.v"
if (!(Test-Path -LiteralPath $converter)) { throw 'Generate the PS7 design first' }
$ip = @(Get-ChildItem "$bd/ipshared" -Recurse -Filter '*.v' |
    Where-Object { $_.Name -match '^(axi_crossbar|axi_infrastructure|axi_register_slice|axi_protocol_converter|generic_baseblocks|axi_data_fifo|fifo_generator)' } |
    Sort-Object Name | ForEach-Object { $_.FullName })
$headers = @(Get-ChildItem "$bd/ipshared" -Recurse -Filter 'axi_infrastructure*.vh')
if ($headers.Count -ne 1) { throw 'Expected one AXI header' }
$include = $headers[0].DirectoryName
$sources = @(Get-ChildItem "$rtl/afe_link/*.v" | Sort-Object Name | ForEach-Object { $_.FullName })
$sources += @("$rtl/trigger_core.v","$rtl/trigger_input.v")
$defs=@()
if ($Gpib) {
    $sources += @("$bd/ip/system_ps7_axi_periph_imp_xbar_0/sim/system_ps7_axi_periph_imp_xbar_0.v",
                  "$bd/sim/system.v","$rtl/gpib/gpib_axi.v","$rtl/gpib/z_gpib.v")
    $defs=@('-d','GPIB_SYSTEM','-i',"$rtl/gpib")
}
if ($S9) {
    $sources += @("$bd/ip/system_ps7_axi_periph_imp_xbar_0/sim/system_ps7_axi_periph_imp_xbar_0.v",
                  "$bd/sim/system.v")
    $defs=@('-d','S9_SYSTEM','-i',"$root/hardware/antminer_s9")
}
Push-Location $out
try {
    & "$Bin/xvlog.bat" -i $include @ip $converter @sources
    if ($LASTEXITCODE) { throw 'converter/RTL compile failed' }
    & "$Bin/xvlog.bat" -sv @defs "$rtl/tb_afe_gp0.sv"
    if ($LASTEXITCODE) { throw 'GP0 bench compile failed' }
    & "$Bin/xelab.bat" tb_afe_gp0 @visibility -s gp0_snap -timescale 1ns/1ps
    if ($LASTEXITCODE) { throw 'GP0 elaboration failed' }
    & "$Bin/xsim.bat" gp0_snap -R -log results.log
    if ($S9 -and !(Select-String -Quiet -Path results.log -Pattern '^S9 PASS GP0 M00')) {
        throw 'S9 GP0 decode failed'
    }
    if ($Gpib -and !(Select-String -Quiet -Path results.log -Pattern '^GPIB PASS GP0 M02')) {
        throw 'GPIB GP0 comparison failed'
    }
    if ($LASTEXITCODE -or !(Select-String -Quiet -Path results.log -Pattern '^RESULT PASS AXI3') -or
        (Select-String -Quiet -Path results.log -Pattern '^Fatal:|^ERROR:')) { throw 'GP0 test failed' }
} finally { Pop-Location }
