# =============================================================================
#  make-ibl.ps1 -- regenerate assets/ibl/<name>/ from an equirectangular HDR
#
#  Uses the prebuilt cmgen.exe that ships with the Filament package
#  (third_party\filament-v1.77.3-windows\bin\cmgen.exe).
#
#  TWO THINGS THAT BITE:
#    1. cmgen names its output after the **deploy directory**, NOT the input HDR:
#         --deploy=assets\ibl                 ->  assets\ibl\ibl_ibl.ktx        (wrong)
#         --deploy=assets\ibl\lightroom_14b   ->  lightroom_14b_ibl.ktx          (right)
#       This script always passes the second form, so you get <name>_ibl.ktx.
#    2. --size is the power-of-two base level of the output cubemap.
#       It only lives in the .ktx it writes, so verify with the little KTX
#       header reader at the bottom (or just look at the file size:
#       256 -> ibl 2.0 MB / skybox 1.5 MB, 512 -> 8.4 MB / 6.3 MB).
#
#  The HDR itself is NOT in this repo (the Filament package does not ship
#  environments/). Point -Hdr at a copy, e.g. from the Filament source tree:
#     <filament-src>\third_party\environments\lightroom_14b.hdr
#
#  Usage:
#     powershell -NoProfile -ExecutionPolicy Bypass -File tools\make-ibl.ps1 `
#         -Hdr D:\filament\third_party\environments\lightroom_14b.hdr
#     powershell ... -File tools\make-ibl.ps1 -Hdr <file.hdr> -Name studio -Size 256
#
#  After regenerating, rebuild (the POST_BUILD step copies assets/ next to the
#  exe) or copy assets\ibl\<name> into build\Release\assets\ibl\ by hand.
#
#  NOTE: keep this file ASCII-only. PowerShell 5.1 reads BOM-less UTF-8 files as
#        ANSI, so any CJK text in here breaks the parser.
# =============================================================================

param(
    [string] $Hdr  = '',
    [string] $Name = 'lightroom_14b',
    [int]    $Size = 512,
    [string] $Root = ''
)

$ErrorActionPreference = 'Stop'

if ($Root -eq '') { $Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path) }
$cmgen = Join-Path $Root 'third_party\filament-v1.77.3-windows\bin\cmgen.exe'
$deploy = Join-Path $Root "assets\ibl\$Name"

if (-not (Test-Path $cmgen)) { throw "missing cmgen: $cmgen" }
if ($Hdr -eq '') { throw '-Hdr <equirect .hdr> is required (the HDR is not part of this repo)' }
if (-not (Test-Path $Hdr)) { throw "missing input HDR: $Hdr" }
if (-not (Test-Path $deploy)) { New-Item -ItemType Directory -Path $deploy | Out-Null }

Write-Host "cmgen --format=ktx --size=$Size --deploy=$deploy $Hdr"
& $cmgen -q -f ktx --size=$Size --deploy="$deploy" $Hdr
if ($LASTEXITCODE -ne 0) { throw "cmgen failed (exit $LASTEXITCODE)" }

# --- verify: read pixelWidth x pixelHeight out of the KTX header ---------------
# Returns a plain string ("512x512") on purpose: returning an array from a PS
# function is a known trap when the caller indexes or does arithmetic on it.
function Get-KtxSize([string] $Path) {
    $b = [IO.File]::ReadAllBytes($Path)
    if ([Text.Encoding]::ASCII.GetString($b, 1, 3) -ne 'KTX') { throw "not a KTX file: $Path" }
    return ('{0}x{1}' -f [BitConverter]::ToUInt32($b, 36), [BitConverter]::ToUInt32($b, 40))
}

Get-ChildItem $deploy -Filter '*.ktx' | ForEach-Object {
    $wh = Get-KtxSize $_.FullName
    $flag = if ($wh -eq "$($Size)x$Size") { 'OK' } else { "MISMATCH (expected $($Size)x$Size)" }
    Write-Host ("  {0,-34} {1,9}  {2,12:N0} B  {3}" -f $_.Name, $wh, $_.Length, $flag)
}
Write-Host 'done.'
