param(
    [string]$Vivado = 'D:\AMDDesignTools\2026.1\Vivado\bin\vivado.bat',
    [ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Name = 's9-gp0',
    [switch]$Afe,
    [switch]$J6
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if ($J6) {
    $Afe = $true
    if (!$PSBoundParameters.ContainsKey("Name")) { $Name = "s9j6" }
} elseif ($Afe -and !$PSBoundParameters.ContainsKey("Name")) { $Name = "s9-afe" }
$out = Join-Path $root "build/$Name"
if (Test-Path -LiteralPath $out) { throw 'Choose a new -Name for a clean build' }
New-Item -ItemType Directory -Path $out | Out-Null
Push-Location $out
try {
    $opts = @()
    $audit = 's9_sta.py'
    if ($Afe) {
        $profile = if ($J6) { 'afe_j6' } else { 'afe' }
        $opts = @('-tclargs',$profile)
        $audit = 's9_afe_sta.py'
    }
    & $Vivado -mode batch -source "$root/hardware/antminer_s9/build.tcl" @opts *> console.txt
    if ($LASTEXITCODE -or !(Select-String -Path console.txt -Pattern '^S9_DONE$')) {
        throw "Vivado failed, see $out/console.txt"
    }
    python "$root/tools/$audit" $out
    if ($LASTEXITCODE) { throw 'S9 STA failed' }
} finally {
    Pop-Location
}
